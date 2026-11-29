#include "cronus/irq.h"
#include <stdint.h>

#include <cronus/device.h>
#include <cronus/gpio.h>
#include <imxrt1062.h>
#include <cronus/config.h>
#include <cm7.h>

#ifndef CONFIG_GPIO1_INTERRUPTS
#error "cronus/config.h must define CONFIG_GPIOn_INTERRUPTS for n = 1..9"
#endif

#define GPIO_FAST_IRQ 99u

#if CONFIG_GPIO6_INTERRUPTS || CONFIG_GPIO7_INTERRUPTS \
    || CONFIG_GPIO8_INTERRUPTS || CONFIG_GPIO9_INTERRUPTS
#define GPIO_FAST_GROUP 1
static void gpio_imxrt_group_isr(void* arg);
#else
#define GPIO_FAST_GROUP 0
#endif

struct gpio_cb {
  gpio_cb_fn fn;
  void* arg;
};

struct gpio_imxrt_config {
  volatile uint32_t* ccgr;
  volatile uint32_t* gdir;
  volatile uint32_t* dr;
  volatile uint32_t* psr;
  uint32_t ccgr_mask;
  volatile uint32_t* icr1;
  volatile uint32_t* icr2;
  volatile uint32_t* imr;
  volatile uint32_t* isr;
  volatile uint32_t* edge;
  volatile struct gpio_cb* cbs;
  uint16_t irq_lo;
  uint16_t irq_hi;
};

struct gpio_imxrt_out_data {
  uint32_t saved_gdir;
  uint32_t saved_dr;
};

static __itcm void gpio_imxrt_port_isr(void* arg);

static int gpio_imxrt_init(const struct device* dev) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(cfg->dr == (volatile uint32_t*)0) {
    return -1;
  }

  if(cfg->ccgr) {
    *cfg->ccgr |= cfg->ccgr_mask;
  }

  if(cfg->cbs && cfg->irq_lo) {
    driver_irq_connect(cfg->irq_lo, gpio_imxrt_port_isr, (void*)dev);
    driver_irq_connect(cfg->irq_hi, gpio_imxrt_port_isr, (void*)dev);
    driver_irq_enable(cfg->irq_lo, 0x80);
    driver_irq_enable(cfg->irq_hi, 0x80);
  }

#if GPIO_FAST_GROUP
  if(cfg->cbs && cfg->irq_lo == 0u) {
    driver_irq_connect(GPIO_FAST_IRQ, gpio_imxrt_group_isr, 0);
    driver_irq_enable(GPIO_FAST_IRQ, 0x80);
  }
#endif
  return 0;
}

static int gpio_imxrt_configure(const struct device* dev, uint32_t pin, uint32_t flags) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(pin >= 32u) {
    return -1;
  }

  if((flags & GPIO_OUTPUT_INIT_LOW) && (flags & GPIO_OUTPUT_INIT_HIGH)) {
    return -1;
  }

  if(flags & GPIO_DIR_OUTPUT) {
    if(flags & GPIO_OUTPUT_INIT_HIGH) {
      *cfg->dr |= (1u << pin);
    } else if (flags & GPIO_OUTPUT_INIT_LOW){
      *cfg->dr &= ~(1u << pin);
    }

    *cfg->gdir |= (1u << pin);
  } else {
    *cfg->gdir &= ~(1u << pin);
  }

  return 0;
}

static int gpio_imxrt_set(const struct device* dev, uint32_t pin, int value) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(pin >= 32u) {
    return -1;
  }

  if(value) {
    *cfg->dr |= (1u << pin);
  } else {
    *cfg->dr &= ~(1u << pin);
  }

  return 0;
}

static int gpio_imxrt_get(const struct device* dev, uint32_t pin) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(pin >= 32u) {
    return -1;
  }

  return (int)((*cfg->psr >> pin) & 1u);
}

static int gpio_imxrt_toggle(const struct device* dev, uint32_t pin) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(pin >= 32u) {
    return -1;
  }

  *cfg->dr ^= (1u << pin);
  return 0;
}

static int gpio_imxrt_suspend(const struct device* dev) {
  const struct gpio_imxrt_config* cfg = dev->config;
  struct gpio_imxrt_out_data* data = dev->data;

  data->saved_dr = *cfg->dr;
  data->saved_gdir = *cfg->gdir;

  if(cfg->ccgr) {
    *cfg->ccgr &= ~cfg->ccgr_mask;
  }

  return 0;
}

static int gpio_imxrt_resume(const struct device* dev) {
  const struct gpio_imxrt_config* cfg = dev->config;
  struct gpio_imxrt_out_data* data = dev->data;

  if(cfg->ccgr) {
    *cfg->ccgr |= cfg->ccgr_mask;
  }

  *cfg->gdir = data->saved_gdir;
  *cfg->dr = data->saved_dr;

  return 0;
}

static int gpio_imxrt_interrupt_configure(const struct device* dev, uint32_t pin, uint32_t mode) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(pin >= 32u || cfg->icr1 == (volatile uint32_t*)0) {
    return -1;
  }

  if(mode > GPIO_INT_EDGE_BOTH) {
    return -1;
  }

  if(mode == GPIO_INT_DISABLE) {
    *cfg->imr &= ~(1u << pin);
    *cfg->edge &= ~(1u << pin);
    return 0;
  }

  if(mode == GPIO_INT_EDGE_BOTH) {
    *cfg->edge |= (1u << pin);
  } else {
    *cfg->edge &= ~(1u << pin);
    uint32_t field = mode - 1u;
    if(pin < 16u) {
      uint32_t sh = 2u * pin;
      *cfg->icr1 = (*cfg->icr1 & ~(3u << sh)) | (field << sh);
    } else {
      uint32_t sh = 2u * (pin - 16u);
      *cfg->icr2 = (*cfg->icr2 & ~(3u << sh)) | (field << sh);
    }
  }

  *cfg->isr = (1u << pin);
  *cfg->imr |= (1u << pin);
  return 0;
}

static int gpio_imxrt_set_callback(const struct device* dev, uint32_t pin, gpio_cb_fn fn, void* arg) {
  const struct gpio_imxrt_config* cfg = dev->config;
  if(pin >= 32u || cfg->cbs == (volatile struct gpio_cb*)0) {
    return -1;
  }

  cfg->cbs[pin].arg = arg;
  cfg->cbs[pin].fn = fn;
  return 0;
}

static __itcm void gpio_imxrt_port_isr(void* arg) {
  const struct device* dev = arg;
  const struct gpio_imxrt_config* cfg = dev->config;

  uint32_t pend = *cfg->isr & *cfg->imr;
  while(pend) {
    uint32_t pin = (uint32_t)__builtin_ctz(pend);
    *cfg->isr = (1u << pin);

    gpio_cb_fn fn = cfg->cbs[pin].fn;
    void* cbarg = cfg->cbs[pin].arg;

    if(fn) {
      fn(dev, pin, cbarg);
    }
    pend &= pend - 1u;
  }
}

static const struct gpio_driver_api gpio_imxrt_api = {
  .gpio_configure = gpio_imxrt_configure,
  .gpio_set = gpio_imxrt_set,
  .gpio_get = gpio_imxrt_get,
  .gpio_toggle = gpio_imxrt_toggle,
  .gpio_interrupt_configure = gpio_imxrt_interrupt_configure,
  .gpio_set_callback = gpio_imxrt_set_callback,
};

#define GPIO_IRQ_FIELDS(base, lo, hi, tbl)            \
  .icr1 = (volatile uint32_t*)((base) + 0x0Cu),       \
  .icr2 = (volatile uint32_t*)((base) + 0x10u),       \
  .imr = (volatile uint32_t*)((base) + 0x14u),        \
  .isr = (volatile uint32_t*)((base) + 0x18u),        \
  .edge = (volatile uint32_t*)((base) + 0x1Cu),       \
  .cbs = (tbl), .irq_lo = (lo), .irq_hi = (hi)

#if CONFIG_GPIO1_INTERRUPTS
static volatile struct gpio_cb gpio1_cbs[32];
#endif
#if CONFIG_GPIO2_INTERRUPTS
static volatile struct gpio_cb gpio2_cbs[32];
#endif
#if CONFIG_GPIO3_INTERRUPTS
static volatile struct gpio_cb gpio3_cbs[32];
#endif
#if CONFIG_GPIO4_INTERRUPTS
static volatile struct gpio_cb gpio4_cbs[32];
#endif
#if CONFIG_GPIO5_INTERRUPTS
static volatile struct gpio_cb gpio5_cbs[32];
#endif
#if CONFIG_GPIO6_INTERRUPTS
static volatile struct gpio_cb gpio6_cbs[32];
#endif
#if CONFIG_GPIO7_INTERRUPTS
static volatile struct gpio_cb gpio7_cbs[32];
#endif
#if CONFIG_GPIO8_INTERRUPTS
static volatile struct gpio_cb gpio8_cbs[32];
#endif
#if CONFIG_GPIO9_INTERRUPTS
static volatile struct gpio_cb gpio9_cbs[32];
#endif

static const struct gpio_imxrt_config gpio1_cfg = {
  .dr   = (volatile uint32_t*)0x401B8000u,
  .gdir = (volatile uint32_t*)0x401B8004u,
  .psr  = (volatile uint32_t*)0x401B8008u,
  .ccgr = &CCM_CCGR1,
  .ccgr_mask = (3u << 26),
#if CONFIG_GPIO1_INTERRUPTS
  GPIO_IRQ_FIELDS(0x401B8000u, 80u, 81u, gpio1_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio1_data;

DEVICE_DEFINE(gpio1, "gpio1", &gpio1_data, &gpio1_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 11);

static const struct gpio_imxrt_config gpio2_cfg = {
  .dr   = (volatile uint32_t*)0x401BC000u,
  .gdir = (volatile uint32_t*)0x401BC004u,
  .psr  = (volatile uint32_t*)0x401BC008u,
  .ccgr = &CCM_CCGR0,
  .ccgr_mask = (3u << 30),
#if CONFIG_GPIO2_INTERRUPTS
  GPIO_IRQ_FIELDS(0x401BC000u, 82u, 83u, gpio2_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio2_data;

DEVICE_DEFINE(gpio2, "gpio2", &gpio2_data, &gpio2_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 10);

static const struct gpio_imxrt_config gpio3_cfg = {
  .dr   = (volatile uint32_t*)0x401C0000u,
  .gdir = (volatile uint32_t*)0x401C0004u,
  .psr  = (volatile uint32_t*)0x401C0008u,
  .ccgr = &CCM_CCGR2,
  .ccgr_mask = (3u << 26),
#if CONFIG_GPIO3_INTERRUPTS
  GPIO_IRQ_FIELDS(0x401C0000u, 84u, 85u, gpio3_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio3_data;

DEVICE_DEFINE(gpio3, "gpio3", &gpio3_data, &gpio3_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 13);

static const struct gpio_imxrt_config gpio4_cfg = {
  .dr   = (volatile uint32_t*)0x401C4000u,
  .gdir = (volatile uint32_t*)0x401C4004u,
  .psr  = (volatile uint32_t*)0x401C4008u,
  .ccgr = &CCM_CCGR3,
  .ccgr_mask = (3u << 12),
#if CONFIG_GPIO4_INTERRUPTS
  GPIO_IRQ_FIELDS(0x401C4000u, 86u, 87u, gpio4_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio4_data;

DEVICE_DEFINE(gpio4, "gpio4", &gpio4_data, &gpio4_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 14);

static const struct gpio_imxrt_config gpio5_cfg = {
  .dr   = (volatile uint32_t*)0x400C0000u,
  .gdir = (volatile uint32_t*)0x400C0004u,
  .psr  = (volatile uint32_t*)0x400C0008u,
  .ccgr = &CCM_CCGR1,
  .ccgr_mask = (3u << 30),
#if CONFIG_GPIO5_INTERRUPTS
  GPIO_IRQ_FIELDS(0x400C0000u, 88u, 89u, gpio5_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio5_data;

DEVICE_DEFINE(gpio5, "gpio5", &gpio5_data, &gpio5_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 15);

static const struct gpio_imxrt_config gpio6_cfg = {
  .dr   = (volatile uint32_t*)0x42000000u,
  .gdir = (volatile uint32_t*)0x42000004u,
  .psr  = (volatile uint32_t*)0x42000008u,
#if CONFIG_GPIO6_INTERRUPTS
  GPIO_IRQ_FIELDS(0x42000000u, 0u, 0u, gpio6_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio6_data;

DEVICE_DEFINE(gpio6, "gpio6", &gpio6_data, &gpio6_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 21);

static const struct gpio_imxrt_config gpio7_cfg = {
  .dr   = (volatile uint32_t*)0x42004000u,
  .gdir = (volatile uint32_t*)0x42004004u,
  .psr  = (volatile uint32_t*)0x42004008u,
#if CONFIG_GPIO7_INTERRUPTS
  GPIO_IRQ_FIELDS(0x42004000u, 0u, 0u, gpio7_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio7_data;

DEVICE_DEFINE(gpio7, "gpio7", &gpio7_data, &gpio7_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 22);

static const struct gpio_imxrt_config gpio8_cfg = {
  .dr = (volatile uint32_t*)0x42008000u,
  .gdir = (volatile uint32_t*)0x42008004u,
  .psr  = (volatile uint32_t*)0x42008008u,
#if CONFIG_GPIO8_INTERRUPTS
  GPIO_IRQ_FIELDS(0x42008000u, 0u, 0u, gpio8_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio8_data;

DEVICE_DEFINE(gpio8, "gpio8", &gpio8_data, &gpio8_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 23);

static const struct gpio_imxrt_config gpio9_cfg = {
  .dr   = (volatile uint32_t*)0x4200C000u,
  .gdir = (volatile uint32_t*)0x4200C004u,
  .psr  = (volatile uint32_t*)0x4200C008u,
#if CONFIG_GPIO9_INTERRUPTS
  GPIO_IRQ_FIELDS(0x4200C000u, 0u, 0u, gpio9_cbs),
#endif
};
static struct gpio_imxrt_out_data gpio9_data;

DEVICE_DEFINE(gpio9, "gpio9", &gpio9_data, &gpio9_cfg, &gpio_imxrt_api,
              gpio_imxrt_init, gpio_imxrt_suspend, gpio_imxrt_resume,
              0, DEVICE_LEVEL_PRE_KERNEL, 24);

#if GPIO_FAST_GROUP

DEVICE_DECLARE(gpio6);
DEVICE_DECLARE(gpio7);
DEVICE_DECLARE(gpio8);
DEVICE_DECLARE(gpio9);

static const struct device* const gpio_fast_devs[] = {
#if CONFIG_GPIO6_INTERRUPTS
  DEVICE_REF(gpio6),
#endif
#if CONFIG_GPIO7_INTERRUPTS
  DEVICE_REF(gpio7),
#endif
#if CONFIG_GPIO8_INTERRUPTS
  DEVICE_REF(gpio8),
#endif
#if CONFIG_GPIO9_INTERRUPTS
  DEVICE_REF(gpio9),
#endif
};

static __itcm void gpio_imxrt_group_isr(void* arg) {
  (void)arg;
  for(uint32_t i = 0; i < sizeof(gpio_fast_devs) / sizeof(gpio_fast_devs[0]); i++) {
    gpio_imxrt_port_isr((void*)gpio_fast_devs[i]);
  }
}

#endif
