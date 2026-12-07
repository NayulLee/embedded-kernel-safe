#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/platform_device.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/uaccess.h>
#include <linux/spinlock.h>
#include <linux/gpio.h>
#include <linux/version.h>  /* LINUX_VERSION_CODE 및 KERNEL_VERSION 정의 필수 */

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Nayul");
MODULE_DESCRIPTION("Raspberry Pi 4B Active Buzzer hrtimer Driver");

#define DEVICE_NAME "buzzer_dev"
#define BUZZER_GPIO_NUM 18

#define BUZZER_MAGIC 'b'
#define BUZZER_SET_PATTERN _IOW(BUZZER_MAGIC, 1, int)
#define BUZZER_STOP        _IO(BUZZER_MAGIC, 2)

static struct gpio_desc *buzzer_gpiod = NULL;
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
        if (buzzer_gpiod)
            gpiod_set_value(buzzer_gpiod, 0);
        spin_unlock_irqrestore(&buzzer_lock, flags);
        return HRTIMER_NORESTART;
    }

    buzzer_state = !buzzer_state;
    if (buzzer_gpiod)
        gpiod_set_value(buzzer_gpiod, buzzer_state);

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
    case BUZZER_SET_PATTERN:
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
            if (buzzer_gpiod)
                gpiod_set_value(buzzer_gpiod, 0);
        }
        spin_unlock_irqrestore(&buzzer_lock, flags);
        break;

    case BUZZER_STOP:
        spin_lock_irqsave(&buzzer_lock, flags);
        toggle_period_ns = 0;
        hrtimer_cancel(&buzzer_timer);
        if (buzzer_gpiod)
            gpiod_set_value(buzzer_gpiod, 0);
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

    major_num = register_chrdev(0, DEVICE_NAME, &fops);
    if (major_num < 0) {
        pr_err("[Buzzer] Major number allocation failed\n");
        return major_num;
    }

    ret = gpio_request(BUZZER_GPIO_NUM, "BUZZER_GPIO");
    if (ret) {
        pr_err("[Buzzer] Failed to request GPIO %d\n", BUZZER_GPIO_NUM);
        unregister_chrdev(major_num, DEVICE_NAME);
        return ret;
    }

    gpio_direction_output(BUZZER_GPIO_NUM, 0);
    buzzer_gpiod = gpio_to_desc(BUZZER_GPIO_NUM);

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
    hrtimer_cancel(&buzzer_timer);
    if (buzzer_gpiod) {
        gpiod_set_value(buzzer_gpiod, 0);
    }
    gpio_free(BUZZER_GPIO_NUM);
    unregister_chrdev(major_num, DEVICE_NAME);
    pr_info("[Buzzer] Driver unloaded\n");
}

module_init(buzzer_init);
module_exit(buzzer_exit);