#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/uaccess.h>
#include <linux/spinlock.h>
#include <linux/version.h>  /* LINUX_VERSION_CODE 및 KERNEL_VERSION 정의 필수 */
#include <linux/io.h>       /* ioremap, iounmap 사용을 위해 추가 */

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Nayul");
MODULE_DESCRIPTION("Raspberry Pi 4B Active Buzzer hrtimer Driver (ioremap)");

#define DEVICE_NAME "buzzer_dev"
#define BUZZER_GPIO_PIN 18

/* Raspberry Pi 4B (BCM2711) GPIO 물리 베이스 주소 (강의자료 9, 14페이지 기준) */
#define GPIO_BASE_ADDR 0xFE200000

#define BUZZER_MAGIC 'b'
#define BUZZER_SET_PATTERN _IOW(BUZZER_MAGIC, 1, int)
#define BUZZER_STOP        _IO(BUZZER_MAGIC, 2)

/* GPIO 레지스터 커널 가상 주소 포인터 */
static volatile uint32_t *gpfsel1 = NULL;
static volatile uint32_t *gpset0  = NULL;
static volatile uint32_t *gpclr0  = NULL;

static struct hrtimer buzzer_timer;
static ktime_t toggle_period_ns;
static int buzzer_state = 0;
static spinlock_t buzzer_lock;
static int major_num;

/* hrtimer 콜백 함수 (Execution Context: Hard IRQ Context) */
static enum hrtimer_restart buzzer_timer_callback(struct hrtimer *timer)
{
    unsigned long flags;

    spin_lock_irqsave(&buzzer_lock, flags);

    if (toggle_period_ns == 0) {
        buzzer_state = 0;
        if (gpclr0)
            *gpclr0 = (1 << BUZZER_GPIO_PIN);
        spin_unlock_irqrestore(&buzzer_lock, flags);
        return HRTIMER_NORESTART;
    }

    buzzer_state = !buzzer_state;
    if (buzzer_state) {
        if (gpset0)
            *gpset0 = (1 << BUZZER_GPIO_PIN); /* GPIO 18 HIGH (부저 ON) */
    } else {
        if (gpclr0)
            *gpclr0 = (1 << BUZZER_GPIO_PIN); /* GPIO 18 LOW (부저 OFF) */
    }

    hrtimer_forward_now(timer, toggle_period_ns);
    spin_unlock_irqrestore(&buzzer_lock, flags);

    return HRTIMER_RESTART;
}

/* ioctl 핸들러 (Execution Context: Process Context) */
static long buzzer_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    int pattern_ms = 0;
    unsigned long flags;

    switch (cmd) {
    case BUZZER_SET_PATTERN: // 주기 설정
        if (copy_from_user(&pattern_ms, (int __user *)arg, sizeof(int)))
            return -EFAULT;

        spin_lock_irqsave(&buzzer_lock, flags);
        if (pattern_ms > 0) {
            toggle_period_ns = ms_to_ktime(pattern_ms);
            if (!hrtimer_is_queued(&buzzer_timer)) {
                hrtimer_start(&buzzer_timer, toggle_period_ns, HRTIMER_MODE_REL);
            }
        } else {
            toggle_period_ns = 0;
            buzzer_state = 0;
            if (gpclr0)
                *gpclr0 = (1 << BUZZER_GPIO_PIN);
        }
        spin_unlock_irqrestore(&buzzer_lock, flags);
        break;

    case BUZZER_STOP:
        spin_lock_irqsave(&buzzer_lock, flags);
        toggle_period_ns = 0;
        buzzer_state = 0;
        hrtimer_cancel(&buzzer_timer);
        if (gpclr0)
            *gpclr0 = (1 << BUZZER_GPIO_PIN);
        spin_unlock_irqrestore(&buzzer_lock, flags);
        break;

    default:
        return -EINVAL;
    }
    return 0;
}

static const struct file_operations fops = {
    .owner = THIS_MODULE,
    .unlocked_ioctl = buzzer_ioctl,
};

static int __init buzzer_init(void)
{
    spin_lock_init(&buzzer_lock);

    major_num = register_chrdev(0, DEVICE_NAME, &fops);
    if (major_num < 0) {
        pr_err("[Buzzer] Major number allocation failed\n");
        return major_num;
    }

    /* 1. GPIO 레지스터 물리 주소를 커널 가상 주소로 매핑 */
    gpfsel1 = (volatile uint32_t *)ioremap(GPIO_BASE_ADDR + 0x04, 4);
    gpset0  = (volatile uint32_t *)ioremap(GPIO_BASE_ADDR + 0x1C, 4);
    gpclr0  = (volatile uint32_t *)ioremap(GPIO_BASE_ADDR + 0x28, 4);

    if (!gpfsel1 || !gpset0 || !gpclr0) {
        pr_err("[Buzzer] ioremap failed\n");
        if (gpfsel1) iounmap(gpfsel1);
        if (gpset0)  iounmap(gpset0);
        if (gpclr0)  iounmap(gpclr0);
        unregister_chrdev(major_num, DEVICE_NAME);
        return -ENOMEM;
    }

    /* 2. GPFSEL1의 24~26번 비트(FSEL18)를 001(출력 모드)로 설정 */
    *gpfsel1 = (*gpfsel1 & ~(0x7 << 24)) | (1 << 24);

    /* 3. 초기 상태는 부저 OFF (LOW)로 설정 */
    *gpclr0 = (1 << BUZZER_GPIO_PIN);

    /* 커널 6.11 이상 호환 분기 처리 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
    hrtimer_setup(&buzzer_timer, buzzer_timer_callback, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
#else
    hrtimer_init(&buzzer_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
    buzzer_timer.function = buzzer_timer_callback;
#endif

    pr_info("[Buzzer] Driver loaded successfully. Major: %d\n", major_num);
    return 0;
}

static void __exit buzzer_exit(void)
{
    /* 타이머를 먼저 완전히 정지시킨 뒤 레지스터 매핑 해제 */
    hrtimer_cancel(&buzzer_timer);

    if (gpclr0) {
        *gpclr0 = (1 << BUZZER_GPIO_PIN);
    }

    if (gpfsel1) iounmap(gpfsel1);
    if (gpset0)  iounmap(gpset0);
    if (gpclr0)  iounmap(gpclr0);

    unregister_chrdev(major_num, DEVICE_NAME);
    pr_info("[Buzzer] Driver unloaded\n");
}

module_init(buzzer_init);
module_exit(buzzer_exit);