#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/device.h>   /* [추가] class_create, device_create 정의 */
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/uaccess.h>
#include <linux/spinlock.h>
#include <linux/version.h>
#include <linux/io.h>
#include "buzzer_ioctl.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Nayul");
MODULE_DESCRIPTION("Raspberry Pi 4B Active Buzzer hrtimer Driver (ioremap)");

#define BUZZER_GPIO_PIN 18
#define GPIO_BASE_ADDR  0xFE200000

/* GPIO 레지스터 커널 가상 주소 포인터 */
static volatile uint32_t *gpfsel1 = NULL;
static volatile uint32_t *gpset0  = NULL;
static volatile uint32_t *gpclr0  = NULL;

static struct hrtimer buzzer_timer;
static ktime_t toggle_period_ns;
static int buzzer_state = 0;
static spinlock_t buzzer_lock;

/* [통일] 문자 장치 주 번호, 장치 클래스, 장치 객체 */
static int major_num;
static struct class *buzzer_class = NULL;
static struct device *buzzer_device = NULL;

/* hrtimer 콜백 함수 (Hard IRQ Context) */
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
            *gpset0 = (1 << BUZZER_GPIO_PIN);
    } else {
        if (gpclr0)
            *gpclr0 = (1 << BUZZER_GPIO_PIN);
    }

    hrtimer_forward_now(timer, toggle_period_ns);
    spin_unlock_irqrestore(&buzzer_lock, flags);

    return HRTIMER_RESTART;
}

/* ioctl 핸들러 (Process Context) */
static long buzzer_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    int pattern_ms = 0;
    unsigned long flags;

    switch (cmd) {
    case BUZZER_SET_PATTERN:
        if (copy_from_user(&pattern_ms, (int __user *)arg, sizeof(int)))
            return -EFAULT;

        spin_lock_irqsave(&buzzer_lock, flags);
        if (pattern_ms > 0) {
            toggle_period_ns = ms_to_ktime(pattern_ms);

            /* [수정] 호출 즉시 부저 ON 상태로 시작 */
            buzzer_state = 1;
            if (gpset0)
                *gpset0 = (1 << BUZZER_GPIO_PIN);

            hrtimer_start(&buzzer_timer, toggle_period_ns, HRTIMER_MODE_REL);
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
    int ret;

    spin_lock_init(&buzzer_lock);

    /* 1. GPIO 레지스터 물리 주소 매핑 및 출력 초기화 (노드 노출 전 완료) */
    gpfsel1 = (volatile uint32_t *)ioremap(GPIO_BASE_ADDR + 0x04, 4);
    gpset0  = (volatile uint32_t *)ioremap(GPIO_BASE_ADDR + 0x1C, 4);
    gpclr0  = (volatile uint32_t *)ioremap(GPIO_BASE_ADDR + 0x28, 4);

    if (!gpfsel1 || !gpset0 || !gpclr0) {
        pr_err("[Buzzer] ioremap failed\n");
        ret = -ENOMEM;
        goto err_unmap;
    }

    *gpfsel1 = (*gpfsel1 & ~(0x7 << 24)) | (1 << 24);
    *gpclr0  = (1 << BUZZER_GPIO_PIN);

    /* 2. hrtimer 초기화 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
    hrtimer_setup(&buzzer_timer, buzzer_timer_callback, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
#else
    hrtimer_init(&buzzer_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
    buzzer_timer.function = buzzer_timer_callback;
#endif

    /* 3. 주 번호 할당 및 /dev/buzzer_dev 자동 생성 */
    major_num = register_chrdev(0, BUZZER_DEVICE_NAME, &fops);
    if (major_num < 0) {
        pr_err("[Buzzer] Major number allocation failed\n");
        ret = major_num;
        goto err_unmap;
    }

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    buzzer_class = class_create(BUZZER_DEVICE_NAME);
#else
    buzzer_class = class_create(THIS_MODULE, BUZZER_DEVICE_NAME);
#endif
    if (IS_ERR(buzzer_class)) {
        pr_err("[Buzzer] class_create failed\n");
        ret = PTR_ERR(buzzer_class);
        goto err_chrdev;
    }

    buzzer_device = device_create(buzzer_class, NULL, MKDEV(major_num, 0), NULL, BUZZER_DEVICE_NAME);
    if (IS_ERR(buzzer_device)) {
        pr_err("[Buzzer] device_create failed\n");
        ret = PTR_ERR(buzzer_device);
        goto err_class;
    }

    pr_info("[Buzzer] Driver loaded (major %d, /dev/%s).\n", major_num, BUZZER_DEVICE_NAME);
    return 0;

err_class:
    class_destroy(buzzer_class);
err_chrdev:
    unregister_chrdev(major_num, BUZZER_DEVICE_NAME);
err_unmap:
    if (gpfsel1) iounmap(gpfsel1);
    if (gpset0)  iounmap(gpset0);
    if (gpclr0)  iounmap(gpclr0);
    return ret;
}

static void __exit buzzer_exit(void)
{
    /* [통일] 디바이스 노드 및 클래스 먼저 제거 후 타이머·GPIO 해제 */
    device_destroy(buzzer_class, MKDEV(major_num, 0));
    class_destroy(buzzer_class);
    unregister_chrdev(major_num, BUZZER_DEVICE_NAME);

    hrtimer_cancel(&buzzer_timer);

    if (gpclr0)
        *gpclr0 = (1 << BUZZER_GPIO_PIN);

    if (gpfsel1) iounmap(gpfsel1);
    if (gpset0)  iounmap(gpset0);
    if (gpclr0)  iounmap(gpclr0);

    pr_info("[Buzzer] Driver unloaded\n");
}

module_init(buzzer_init);
module_exit(buzzer_exit);