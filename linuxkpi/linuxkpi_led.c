/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * LinuxKPI LED class and trigger service.
 *
 * The compiled rtw88 driver registers a LED class device whose
 * default_trigger is mac80211's throughput trigger.  mac80211 registers that
 * trigger later, during ieee80211_register_hw(), so binding has to work in
 * both registration orders.  The rtw88 brightness callback performs USB
 * register I/O and therefore runs on a dedicated LED workqueue, not on the
 * shared system queue; traffic blinking uses a one-shot timer that toggles
 * the work item.
 */
#include "linuxkpi_core.h"

static spinlock_t lkpi_led_lock;
static LIST_HEAD(lkpi_led_cdevs);
static LIST_HEAD(lkpi_led_triggers);
static struct workqueue_struct *lkpi_led_wq;

void lkpi_led_core_init(void)
{
    if (lkpi_led_wq == NULL)
        lkpi_led_wq = lkpi_alloc_workqueue("lkpi-led", 0, 1);
}

static struct led_trigger *lkpi_led_find_trigger(const char *name)
{
    struct led_trigger *trigger;

    if (name == NULL)
        return NULL;
    list_for_each_entry(trigger, &lkpi_led_triggers, node)
    {
        if (trigger->name != NULL && strcmp(trigger->name, name) == 0)
            return trigger;
    }
    return NULL;
}

static enum led_brightness lkpi_led_on_value(const struct led_classdev *led)
{
    return led->max_brightness != LED_OFF ? led->max_brightness : LED_FULL;
}

/* Called with lkpi_led_lock held. */
static void lkpi_led_queue_brightness(struct led_classdev *led, enum led_brightness brightness)
{
    struct workqueue_struct *wq = lkpi_led_wq != NULL ? lkpi_led_wq : lkpi_system_wq;

    led->set_brightness = brightness;
    (void)queue_work(wq, &led->set_brightness_work);
}

/* Called with lkpi_led_lock held. */
static void lkpi_led_stop_blink_locked(struct led_classdev *led)
{
    led->blink_active = false;
    led->blink_oneshot = false;
    (void)del_timer(&led->blink_timer);
}

/* Called with lkpi_led_lock held. */
static void lkpi_led_arm_blink_locked(struct led_classdev *led)
{
    unsigned long delay = led->blink_on ? led->blink_delay_on : led->blink_delay_off;

    if (delay == 0)
        delay = 1;
    (void)mod_timer(&led->blink_timer, jiffies + delay);
}

/* Called with lkpi_led_lock held. */
static void lkpi_led_bind_locked(struct led_classdev *led, struct led_trigger *trigger)
{
    struct led_trigger *old;

    if (led->trigger == trigger)
        return;

    old = led->trigger;
    if (old != NULL) {
        lkpi_led_stop_blink_locked(led);
        if (old->deactivate != NULL)
            old->deactivate(led);
        led->trigger = NULL;
    }
    if (trigger != NULL) {
        led->trigger = trigger;
        if (trigger->activate != NULL)
            (void)trigger->activate(led);
    }
}

static void lkpi_led_brightness_work(struct work_struct *work)
{
    struct led_classdev *led = container_of(work, struct led_classdev, set_brightness_work);
    enum led_brightness brightness;
    unsigned long long flags;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    if (!led->registered) {
        lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
        return;
    }
    brightness = led->set_brightness;
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);

    if (led->brightness_set_blocking != NULL)
        (void)led->brightness_set_blocking(led, brightness);
    else if (led->brightness_set != NULL)
        led->brightness_set(led, brightness);

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    led->brightness = brightness;
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
}

static void lkpi_led_blink_timer(struct timer_list *timer)
{
    struct led_classdev *led = from_timer(led, timer, blink_timer);
    unsigned long long flags;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    if (!led->registered || !led->blink_active) {
        lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
        return;
    }

    if (led->blink_on) {
        led->blink_on = false;
        lkpi_led_queue_brightness(led, LED_OFF);
        if (led->blink_oneshot) {
            led->blink_active = false;
            led->blink_oneshot = false;
        } else {
            mod_timer(&led->blink_timer, jiffies + led->blink_delay_off);
        }
    } else {
        led->blink_on = true;
        lkpi_led_queue_brightness(led, lkpi_led_on_value(led));
        mod_timer(&led->blink_timer, jiffies + led->blink_delay_on);
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
}

int lkpi_led_trigger_register(struct led_trigger *trigger)
{
    struct led_classdev *led;
    unsigned long long flags;

    if (trigger == NULL)
        return -EINVAL;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    if (trigger->registered) {
        lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
        return 0;
    }
    trigger->registered = true;
    trigger->brightness = LED_OFF;
    INIT_LIST_HEAD(&trigger->node);
    list_add_tail(&trigger->node, &lkpi_led_triggers);

    list_for_each_entry(led, &lkpi_led_cdevs, node)
    {
        if (led->trigger == NULL && led->default_trigger != NULL && trigger->name != NULL &&
            strcmp(led->default_trigger, trigger->name) == 0)
            lkpi_led_bind_locked(led, trigger);
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);

    return 0;
}

void lkpi_led_trigger_unregister(struct led_trigger *trigger)
{
    struct led_classdev *led;
    unsigned long long flags;

    if (trigger == NULL)
        return;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    if (trigger->registered) {
        list_del_init(&trigger->node);
        list_for_each_entry(led, &lkpi_led_cdevs, node)
        {
            if (led->trigger == trigger)
                lkpi_led_bind_locked(led, NULL);
        }
        trigger->registered = false;
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
}

void lkpi_led_trigger_event(struct led_trigger *trigger, enum led_brightness brightness)
{
    struct led_classdev *led;
    unsigned long long flags;

    if (trigger == NULL)
        return;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    trigger->brightness = brightness;
    list_for_each_entry(led, &lkpi_led_cdevs, node)
    {
        if (led->trigger != trigger)
            continue;
        lkpi_led_stop_blink_locked(led);
        lkpi_led_queue_brightness(led, brightness);
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
}

void lkpi_led_trigger_blink(struct led_trigger *trigger, unsigned long delay_on, unsigned long delay_off)
{
    struct led_classdev *led;
    unsigned long on_jiffies;
    unsigned long off_jiffies;
    unsigned long long flags;

    if (trigger == NULL)
        return;

    on_jiffies = msecs_to_jiffies(delay_on);
    off_jiffies = msecs_to_jiffies(delay_off);
    if (delay_on != 0 && on_jiffies == 0)
        on_jiffies = 1;
    if (delay_off != 0 && off_jiffies == 0)
        off_jiffies = 1;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    list_for_each_entry(led, &lkpi_led_cdevs, node)
    {
        if (led->trigger != trigger)
            continue;

        if (delay_off == 0) {
            lkpi_led_stop_blink_locked(led);
            lkpi_led_queue_brightness(led, delay_on == 0 ? LED_OFF : lkpi_led_on_value(led));
            continue;
        }
        if (delay_on == 0) {
            lkpi_led_stop_blink_locked(led);
            lkpi_led_queue_brightness(led, LED_OFF);
            continue;
        }
        if (led->blink_active && !led->blink_oneshot && led->blink_delay_on == on_jiffies &&
            led->blink_delay_off == off_jiffies) {
            /*
             * blink_active is the requested state, not proof that the
             * one-shot timer is still armed.  A lost timer event used to
             * leave the LED frozen forever because the next throughput tick
             * took this early return.  Re-arm the remaining half of the
             * cycle whenever the timer is no longer pending; the timer
             * callback holds the same lock and re-arms before releasing it,
             * so this cannot race a live callback.
             */
            if (!timer_pending(&led->blink_timer))
                lkpi_led_arm_blink_locked(led);
            continue;
        }

        led->blink_delay_on = on_jiffies;
        led->blink_delay_off = off_jiffies;
        if (!led->blink_active) {
            led->blink_active = true;
            led->blink_oneshot = false;
            led->blink_on = true;
            lkpi_led_queue_brightness(led, lkpi_led_on_value(led));
            lkpi_led_arm_blink_locked(led);
        } else if (!timer_pending(&led->blink_timer)) {
            lkpi_led_arm_blink_locked(led);
        }
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
}

void lkpi_led_trigger_blink_oneshot(struct led_trigger *trigger, unsigned long delay_on, unsigned long delay_off,
                                    int invert)
{
    struct led_classdev *led;
    unsigned long on_jiffies;
    unsigned long off_jiffies;
    unsigned long first_jiffies;
    unsigned long long flags;

    if (trigger == NULL)
        return;

    on_jiffies = msecs_to_jiffies(delay_on);
    off_jiffies = msecs_to_jiffies(delay_off);
    if (delay_on != 0 && on_jiffies == 0)
        on_jiffies = 1;
    if (delay_off != 0 && off_jiffies == 0)
        off_jiffies = 1;
    first_jiffies = invert ? off_jiffies : on_jiffies;
    if (first_jiffies == 0)
        first_jiffies = 1;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    list_for_each_entry(led, &lkpi_led_cdevs, node)
    {
        if (led->trigger != trigger)
            continue;
        if (delay_on == 0 && delay_off == 0)
            continue;

        lkpi_led_stop_blink_locked(led);
        led->blink_delay_on = on_jiffies;
        led->blink_delay_off = off_jiffies;
        led->blink_active = true;
        led->blink_oneshot = true;
        led->blink_on = !invert;
        lkpi_led_queue_brightness(led, invert ? LED_OFF : lkpi_led_on_value(led));
        mod_timer(&led->blink_timer, jiffies + first_jiffies);
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);
}

int lkpi_led_classdev_register(struct device *dev, struct led_classdev *led)
{
    struct led_trigger *trigger;
    unsigned long long flags;

    (void)dev;
    if (led == NULL)
        return -EINVAL;

    INIT_LIST_HEAD(&led->node);
    INIT_WORK(&led->set_brightness_work, lkpi_led_brightness_work);
    timer_setup(&led->blink_timer, lkpi_led_blink_timer, 0);
    led->trigger = NULL;
    led->set_brightness = led->brightness;
    led->blink_delay_on = 0;
    led->blink_delay_off = 0;
    led->blink_active = false;
    led->blink_on = false;
    led->blink_oneshot = false;
    led->registered = true;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    list_add_tail(&led->node, &lkpi_led_cdevs);
    trigger = lkpi_led_find_trigger(led->default_trigger);
    if (trigger != NULL)
        lkpi_led_bind_locked(led, trigger);
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);

    return 0;
}

void lkpi_led_classdev_unregister(struct led_classdev *led)
{
    unsigned long long flags;

    if (led == NULL)
        return;

    flags = lkpi_spin_lock_irqsave(&lkpi_led_lock);
    if (led->registered) {
        list_del_init(&led->node);
        lkpi_led_bind_locked(led, NULL);
        lkpi_led_stop_blink_locked(led);
        led->registered = false;
    }
    lkpi_spin_unlock_irqrestore(&lkpi_led_lock, flags);

    timer_delete_sync(&led->blink_timer);
    cancel_work_sync(&led->set_brightness_work);
}
