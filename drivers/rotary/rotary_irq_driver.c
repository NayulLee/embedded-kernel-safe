// SPDX-License-Identifier: GPL-2.0
/* Raspberry Pi 4의 GPIO 설정과 입력값은 레지스터를 직접 읽고 써서 다룬다.
 * 인터럽트 등록 시에는 BCM 핀 번호를 리눅스 IRQ 번호로 변환한다.
 */
#include "../../include/rotary_event.h" // 헤더 경로 수정
#include <linux/module.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/irqdomain.h>
#include <linux/irq.h>
#include <linux/interrupt.h>
#include <linux/kfifo.h>
#include <linux/ktime.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/version.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

/* 문자 장치 이름, 주 번호, 장치 클래스와 장치 객체 */
#define DEVICE_NAME "rotary_encoder"
static int major;
static struct class *cls;
static struct device *dev;

/* LEVEL0은 GPIO 0~31의 현재 전압 상태를 읽는 오프셋이고,
 * PULL0은 핀별 풀업·풀다운 설정 레지스터 묶음의 시작 오프셋이다. */
#define GPIO_BASE_ADDR 0xFE200000
#define GPIO_INTC_NAME "brcm,bcm2711-gpio"
#define LEVEL0 0x34
#define PULL0 0xe4
#define CLK 17
#define DT 27
#define SW 22

static const unsigned int pins[] = {CLK, DT, SW};
static int irqs[ARRAY_SIZE(pins)];
static unsigned int saved_func[ARRAY_SIZE(pins)], saved_pull;
static void __iomem *regs;
static DEFINE_SPINLOCK(lock);
static DECLARE_WAIT_QUEUE_HEAD(events_ready);
static DEFINE_KFIFO(events, struct rotary_event, 256);
static unsigned int previous;
static int movement;
static bool pressed;
/* 노브 한 칸을 몇 번의 신호 변화로 셀지 실물에 맞춰 설정한다.
 * 기본값은 4이며, 실제 시계 방향이 반대로 표시되면 reverse를 켠다. */
static unsigned int edges_per_step = 4;
module_param(edges_per_step, uint, 0444);
static bool reverse;
module_param(reverse, bool, 0444);

/* 두 핀의 전압을 CLK가 상위 비트, DT가 하위 비트인 상태값으로 묶는다.
 * 예를 들어 CLK가 높고 DT가 낮으면 이진수 10, 즉 표의 인덱스 2다. */
static unsigned int phase(u32 levels)
{
	return (!!(levels & BIT(CLK)) << 1) | !!(levels & BIT(DT));
}

/* 호출자는 이미 lock을 잡고 있다. 이벤트를 큐에 넣은 뒤 read() 대기자를 깨운다.
 * 큐가 가득 차면 가장 오래된 이벤트 한 건을 버린다. timestamp_ns는
 * 이벤트 생성 시점의 단조 시각으로, 두 회전 이벤트의 시간 차를 구하는 데 쓴다. */
static void emit_event(int action)
{
	struct rotary_event event = { .timestamp_ns = ktime_get_ns(), .action = action };

	if (kfifo_is_full(&events))
		kfifo_skip(&events);
	kfifo_put(&events, event);
	wake_up_interruptible(&events_ready);
}

static irqreturn_t rotation_irq(int irq, void *cookie)
{
	/* 행은 직전 상태, 열은 현재 상태다. 순서는 양쪽 모두 00, 01, 10, 11이다.
	 * 00 → 01 → 11 → 10 → 00이면 +1이 네 번 쌓이고 역순이면 -1이 네 번 쌓인다.
	 * 접점이 00 → 01 → 00으로 튀면 +1과 -1이 상쇄된다.
	 */
	static const s8 delta[4][4] = {
		{ 0,  1, -1,  0},
		{-1,  0,  0,  1},
		{ 1,  0,  0, -1},
		{ 0, -1,  1,  0},
	};
	unsigned long flags;
	unsigned int next;

	spin_lock_irqsave(&lock, flags);
	next = phase(readl(regs + LEVEL0));
	if ((previous ^ next) == 3)
		movement = 0; /* XOR가 11이면 두 비트가 동시에 달라져 중간 경로를 알 수 없다. */
	else
		movement += delta[previous][next];
	previous = next;
	if (abs(movement) >= edges_per_step) {
		emit_event(((movement > 0) ^ reverse) ? ROTARY_CW : ROTARY_CCW);
		movement = 0;
	}
	spin_unlock_irqrestore(&lock, flags);
	return IRQ_HANDLED;
}

/* SW는 풀업 입력이므로 놓으면 1, 누르면 0이다. 직전 확인 때 놓여 있던
 * 버튼이 눌린 경우에만 클릭을 넣어, 계속 누르고 있어도 한 번만 센다. */
static void sample_button(struct work_struct *work)
{
	unsigned long flags;
	bool down;

	spin_lock_irqsave(&lock, flags);
	down = !(readl(regs + LEVEL0) & BIT(SW));
	if (down && !pressed)
		emit_event(ROTARY_CLICK);
	pressed = down;
	spin_unlock_irqrestore(&lock, flags);
}
static DECLARE_DELAYED_WORK(button_work, sample_button);

static irqreturn_t button_irq(int irq, void *cookie)
{
	/* 접점이 튀어 에지가 다시 들어오면 판독을 다시 20ms 뒤로 미룬다.
	 * IRQ 처리기에서는 판독만 예약하고, 실제 SW 상태는 sample_button에서 읽는다. */
	mod_delayed_work(system_wq, &button_work, msecs_to_jiffies(20));
	return IRQ_HANDLED;
}

/* 응용 프로그램이 장치 파일을 열거나 닫을 때 호출된다. */
static int rotary_open(struct inode *inode, struct file *file)
{
	pr_info("Device driver %s is opened.\n", DEVICE_NAME);
	return 0;
}

static int rotary_release(struct inode *inode, struct file *file)
{
	pr_info("Device driver %s is closed.\n", DEVICE_NAME);
	return 0;
}

/* read() 한 번에 가장 오래된 이벤트 한 건을 사용자 버퍼에 복사한다.
 * 큐가 비면 일반 모드는 잠들고, 비차단 모드는 -EAGAIN을 반환한다.
 * 깨어난 사이 다른 읽기 요청이 먼저 가져갈 수 있으므로 반복문에서 다시 꺼낸다. */
static ssize_t rotary_read(struct file *file, char __user *buf, size_t len, loff_t *pos)
{
	struct rotary_event event;
	int err;

	if (!len)
		return 0;
	if (len < sizeof(event))
		return -EINVAL;
	while (!kfifo_out_spinlocked(&events, &event, 1, &lock)) {
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		err = wait_event_interruptible(events_ready, !kfifo_is_empty(&events));
		if (err)
			return err;
	}
	if (copy_to_user(buf, &event, sizeof(event)))
		return -EFAULT;
	return sizeof(event);
}

static __poll_t rotary_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &events_ready, wait);
	return kfifo_is_empty(&events) ? 0 : EPOLLIN | EPOLLRDNORM;
}

/* 장치 파일에 대한 시스템 호출을 이 드라이버의 함수와 연결한다. */
static const struct file_operations rotary_fops = {
	.owner = THIS_MODULE,
	.open = rotary_open,
	.release = rotary_release,
	.read = rotary_read,
	.poll = rotary_poll,
};

/* 한 레지스터를 여러 핀이 공유한다. mask를 shift만큼 옮겨 해당 핀의
 * 비트만 지우고 새 값을 넣는다. 반환한 이전 필드 값은 종료 시 복원한다. */
static u32 set_field(unsigned int offset, unsigned int shift, u32 mask, u32 value)
{
	u32 old = readl(regs + offset);
	writel((old & ~(mask << shift)) | (value << shift), regs + offset);
	return (old >> shift) & mask;
}

static void restore_gpio(void)
{
	int i;
	set_field(PULL0 + 4 * (SW / 16), 2 * (SW % 16), 3, saved_pull);
	for (i = 0; i < ARRAY_SIZE(pins); i++)
		set_field(4 * (pins[i] / 10), 3 * (pins[i] % 10), 7, saved_func[i]);
	iounmap(regs);
}

/* 모듈 초기화 */
static int __init rotary_init(void)
{
	struct device_node *gpio_node;
	struct irq_fwspec pin_irq = {
		.param_count = 2,
		.param = { 0, IRQ_TYPE_EDGE_BOTH },
	};
	int i, err;
	u32 levels;

	if (edges_per_step != 1 && edges_per_step != 2 && edges_per_step != 4)
		return -EINVAL;
	/* GPIO 물리 주소를 매핑한 뒤 세 핀의 기능 선택 필드를 000(입력)으로 설정한다.
	 * GPFSEL은 레지스터당 10핀, 핀당 3비트다. 예를 들어 GPIO17은
	 * GPFSEL1(오프셋 4)의 비트 23~21에 해당한다. */
	regs = ioremap(GPIO_BASE_ADDR, 0x100);
	if (!regs)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(pins); i++)
		saved_func[i] = set_field(4 * (pins[i] / 10), 3 * (pins[i] % 10), 7, 0);
	/* 풀 설정은 레지스터당 16핀, 핀당 2비트다. SW(GPIO22)는 두 번째
	 * 레지스터의 비트 13~12에 01을 써서 내부 풀업을 켠다. */
	saved_pull = set_field(PULL0 + 4 * (SW / 16), 2 * (SW % 16), 3, 1);
	levels = readl(regs + LEVEL0);
	previous = phase(levels);
	pressed = !(levels & BIT(SW));
	/* 강의 예제와 같은 컨트롤러를 찾는다. 뱅크 IRQ는 커널이 처리하고,
	 * 여기서는 컨트롤러의 두 셀(BCM 핀 번호, 에지 종류)로 핀별 IRQ를 얻는다. */
	gpio_node = of_find_compatible_node(NULL, NULL, GPIO_INTC_NAME);
	if (!gpio_node) {
		pr_err("%s: GPIO controller %s not found\n", DEVICE_NAME, GPIO_INTC_NAME);
		restore_gpio();
		return -ENODEV;
	}
	pin_irq.fwnode = of_fwnode_handle(gpio_node);
	for (i = 0; i < ARRAY_SIZE(pins); i++) {
		pin_irq.param[0] = pins[i];
		irqs[i] = irq_create_fwspec_mapping(&pin_irq);
		if (!irqs[i]) {
			pr_err("%s: failed to map BCM%u to IRQ\n", DEVICE_NAME, pins[i]);
			err = -ENXIO;
			break;
		}
		err = request_irq(irqs[i], pins[i] == SW ? button_irq : rotation_irq,
				  IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
				  "vault_rotary", &irqs[i]);
		if (err) {
			pr_err("%s: request_irq BCM%u IRQ%d failed: %d\n",
			       DEVICE_NAME, pins[i], irqs[i], err);
			break;
		}
	}
	of_node_put(gpio_node);
	if (i < ARRAY_SIZE(pins))
		goto unwind;
	/* 세 핀의 인터럽트 등록이 끝나면 주 번호를 할당받고 /dev/rotary_encoder를 만든다. */
	major = register_chrdev(0, DEVICE_NAME, &rotary_fops);
	if (major < 0) {
		err = major;
		goto unwind;
	}
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	cls = class_create(DEVICE_NAME);
#else
	cls = class_create(THIS_MODULE, DEVICE_NAME);
#endif
	if (IS_ERR(cls)) {
		err = PTR_ERR(cls);
		goto unregister_device;
	}
	dev = device_create(cls, NULL, MKDEV(major, 0), NULL, DEVICE_NAME);
	if (IS_ERR(dev)) {
		err = PTR_ERR(dev);
		class_destroy(cls);
		goto unregister_device;
	}
	pr_info("%s initialized (major %d).\n", DEVICE_NAME, major);
	return 0;

unregister_device:
	unregister_chrdev(major, DEVICE_NAME);
unwind:
	while (i-- > 0)
		free_irq(irqs[i], &irqs[i]);
	cancel_delayed_work_sync(&button_work);
	restore_gpio();
	return err;
}

/* 모듈 종료: IRQ를 해제한 뒤 예약된 버튼 작업까지 끝내고 GPIO를 복원한다. */
static void __exit rotary_exit(void)
{
	int i;
	device_destroy(cls, MKDEV(major, 0));
	class_destroy(cls);
	unregister_chrdev(major, DEVICE_NAME);
	for (i = 0; i < ARRAY_SIZE(pins); i++)
		free_irq(irqs[i], &irqs[i]);
	cancel_delayed_work_sync(&button_work);
	restore_gpio();
	pr_info("%s removed.\n", DEVICE_NAME);
}
module_init(rotary_init);
module_exit(rotary_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("BCM2711 vault rotary encoder and push button");
