/**
 * @file efr32fg22.h
 * @brief Minimal EFR32FG22 Series 2 peripheral register definitions
 *
 * Addresses and bitfields match Silicon Labs' official CMSIS DFP
 * (efr32fg22c121f256gm40.h, GeckoPlatform_EFR32FG22_DFP).
 */

#ifndef EFR32FG22_H
#define EFR32FG22_H

#include <stdint.h>

#define __IO volatile
#define __I  volatile const

/* ── Cortex-M33 SysTick ─────────────────────────────────────────────────── */
typedef struct {
    __IO uint32_t CTRL;
    __IO uint32_t LOAD;
    __IO uint32_t VAL;
    __I  uint32_t CALIB;
} SysTick_TypeDef;

#define SYSTICK             ((SysTick_TypeDef *)0xE000E010UL)
#define SYSTICK_CTRL_EN     (1UL << 0)
#define SYSTICK_CTRL_CLKS   (1UL << 2)
#define SYSTICK_CTRL_FLAG   (1UL << 16)

/* ── Cortex-M33 SCB / NVIC ──────────────────────────────────────────────── */
#define SCB_SCR             (*(volatile uint32_t *)0xE000ED10UL)
#define SCB_AIRCR           (*(volatile uint32_t *)0xE000ED0CUL)
#define SCB_SCR_SLEEPDEEP   (1UL << 2)
#define SCB_AIRCR_SYSRESET  (0x05FA0000UL | (1UL << 2))

#define NVIC_ISER(n)        (*(volatile uint32_t *)(0xE000E100UL + 4UL * (uint32_t)(n)))
#define NVIC_ICER(n)        (*(volatile uint32_t *)(0xE000E180UL + 4UL * (uint32_t)(n)))
#define NVIC_ICPR(n)        (*(volatile uint32_t *)(0xE000E280UL + 4UL * (uint32_t)(n)))

static inline void nvic_enable(uint8_t irqn)  { NVIC_ISER(irqn >> 5) = 1UL << (irqn & 31u); }
static inline void nvic_disable(uint8_t irqn) { NVIC_ICER(irqn >> 5) = 1UL << (irqn & 31u); }
static inline void nvic_clear(uint8_t irqn)   { NVIC_ICPR(irqn >> 5) = 1UL << (irqn & 31u); }

#define BURTC_IRQn          18u

/* ── Peripheral base addresses (Secure / default reset mapping) ─────────── */
#define EMU_BASE            0x40004000UL
#define CMU_BASE            0x40008000UL
#define HFXO0_BASE          0x4000C000UL
#define MSC_BASE            0x40030000UL
#define GPIO_BASE           0x4003C000UL
#define TIMER0_BASE         0x40048000UL
#define USART0_BASE         0x4005C000UL
#define USART1_BASE         0x40060000UL
#define BURTC_BASE          0x40064000UL
#define SYSCFG_BASE         0x4007C000UL
#define IADC0_BASE          0x4A004000UL
#define I2C0_BASE           0x4A010000UL
#define DEVINFO_BASE        0x0FE08000UL

/* ── CMU ────────────────────────────────────────────────────────────────── */
typedef struct {
    __I  uint32_t IPVERSION;            /* +0x000 */
    uint32_t      RESERVED0[1];
    __I  uint32_t STATUS;               /* +0x008 */
    uint32_t      RESERVED1[1];
    __IO uint32_t LOCK;                 /* +0x010 */
    __IO uint32_t WDOGLOCK;             /* +0x014 */
    uint32_t      RESERVED2[2];
    __IO uint32_t IF;                   /* +0x020 */
    __IO uint32_t IEN;                  /* +0x024 */
    uint32_t      RESERVED3[10];
    __IO uint32_t CALCMD;               /* +0x050 */
    __IO uint32_t CALCTRL;              /* +0x054 */
    __I  uint32_t CALCNT;               /* +0x058 */
    uint32_t      RESERVED4[2];
    __IO uint32_t CLKEN0;               /* +0x064 */
    __IO uint32_t CLKEN1;               /* +0x068 */
    uint32_t      RESERVED5[1];
    __IO uint32_t SYSCLKCTRL;           /* +0x070 */
    uint32_t      RESERVED6[43];
    __IO uint32_t EM01GRPACLKCTRL;      /* +0x120 */
    __IO uint32_t EM01GRPBCLKCTRL;      /* +0x124 */
    uint32_t      RESERVED7[6];
    __IO uint32_t EM23GRPACLKCTRL;      /* +0x140 */
    uint32_t      RESERVED8[7];
    __IO uint32_t EM4GRPACLKCTRL;       /* +0x160 */
    uint32_t      RESERVED9[7];
    __IO uint32_t IADCCLKCTRL;          /* +0x180 */
} CMU_TypeDef;

#define CMU                         ((CMU_TypeDef *)CMU_BASE)
#define CMU_CLKEN0_TIMER0           (1UL << 4)
#define CMU_CLKEN0_USART0           (1UL << 8)
#define CMU_CLKEN0_USART1           (1UL << 9)
#define CMU_CLKEN0_IADC0            (1UL << 10)
#define CMU_CLKEN0_I2C0             (1UL << 14)
#define CMU_CLKEN0_SYSCFG           (1UL << 16)
#define CMU_CLKEN0_HFRCO0           (1UL << 18)
#define CMU_CLKEN0_HFXO0            (1UL << 19)
#define CMU_CLKEN0_LFRCO            (1UL << 21)
#define CMU_CLKEN0_GPIO             (1UL << 26)
#define CMU_CLKEN0_BURTC            (1UL << 29)

#define CMU_SYSCLKCTRL_CLKSEL_FSRCO     1UL
#define CMU_SYSCLKCTRL_CLKSEL_HFRCODPLL 2UL
#define CMU_SYSCLKCTRL_CLKSEL_HFXO      3UL

#define CMU_EM01GRPACLK_HFRCODPLL       1UL
#define CMU_EM01GRPACLK_HFXO            2UL
#define CMU_EM01GRPACLK_FSRCO           3UL

#define CMU_IADCCLK_EM01GRPACLK         1UL
#define CMU_IADCCLK_FSRCO               2UL

#define CMU_EM4GRPACLK_LFRCO            1UL

#define CMU_CLKEN0_SET                  (*(volatile uint32_t *)(CMU_BASE + 0x1064UL))
#define CMU_CLKEN0_CLR                  (*(volatile uint32_t *)(CMU_BASE + 0x2064UL))
#define CMU_CLKEN1_SET                  (*(volatile uint32_t *)(CMU_BASE + 0x1068UL))
#define CMU_CLKEN1_CLR                  (*(volatile uint32_t *)(CMU_BASE + 0x2068UL))
#define CMU_CRYPTOACCCLKCTRL            (*(volatile uint32_t *)(CMU_BASE + 0x0260UL))
#define CMU_CRYPTOACCCLKCTRL_SET        (*(volatile uint32_t *)(CMU_BASE + 0x1260UL))
#define CMU_CRYPTOACCCLKCTRL_CLR        (*(volatile uint32_t *)(CMU_BASE + 0x2260UL))

/* ── SYSCFG & DEVINFO ───────────────────────────────────────────────────── */
#define SYSCFG_CHIPREV                  (*(volatile uint32_t *)(SYSCFG_BASE + 0x014UL))
#define DEVINFO_EUI64L                  (*(volatile const uint32_t *)(DEVINFO_BASE + 0x048UL))
#define DEVINFO_EUI64H                  (*(volatile const uint32_t *)(DEVINFO_BASE + 0x04CUL))

/* ── BURTC ──────────────────────────────────────────────────────────────── */
typedef struct {
    __I  uint32_t IPVERSION;            /* +0x00 */
    __IO uint32_t EN;                   /* +0x04 */
    __IO uint32_t CFG;                  /* +0x08 */
    __IO uint32_t CMD;                  /* +0x0C */
    __I  uint32_t STATUS;               /* +0x10 */
    __IO uint32_t IF;                   /* +0x14 */
    __IO uint32_t IEN;                  /* +0x18 */
    __IO uint32_t PRECNT;               /* +0x1C */
    __IO uint32_t CNT;                  /* +0x20 */
    __IO uint32_t EM4WUEN;              /* +0x24 */
    __I  uint32_t SYNCBUSY;             /* +0x28 */
    __IO uint32_t LOCK;                 /* +0x2C */
    __IO uint32_t COMP;                 /* +0x30 */
} BURTC_TypeDef;

#define BURTC                           ((BURTC_TypeDef *)BURTC_BASE)
#define BURTC_CLR                       ((BURTC_TypeDef *)(BURTC_BASE + 0x2000UL))
#define BURTC_EN_EN                     (1UL << 0)
#define BURTC_CFG_CNTPRESC_DIV32        (5UL << 4)  /* 32768 / 32 = 1024 Hz */
#define BURTC_CMD_START                 (1UL << 0)
#define BURTC_CMD_STOP                  (1UL << 1)
#define BURTC_IF_COMP                   (1UL << 1)
#define BURTC_IEN_COMP                  (1UL << 1)

/* ── HFXO0 ──────────────────────────────────────────────────────────────── */
typedef struct {
    __I  uint32_t IPVERSION;            /* +0x000 */
    uint32_t      RESERVED0[3];
    __IO uint32_t XTALCFG;              /* +0x010 */
    uint32_t      RESERVED1[1];
    __IO uint32_t XTALCTRL;             /* +0x018 */
    uint32_t      RESERVED2[1];
    __IO uint32_t CFG;                  /* +0x020 */
    uint32_t      RESERVED3[1];
    __IO uint32_t CTRL;                 /* +0x028 */
    uint32_t      RESERVED4[9];
    __IO uint32_t CMD;                  /* +0x050 */
    uint32_t      RESERVED5[1];
    __I  uint32_t STATUS;               /* +0x058 */
} HFXO_TypeDef;

#define HFXO0                       ((HFXO_TypeDef *)HFXO0_BASE)
#define HFXO_CTRL_FORCEEN           (1UL << 0)
#define HFXO_CTRL_DISONDEMAND       (1UL << 1)
#define HFXO_STATUS_RDY             (1UL << 0)
#define HFXO_STATUS_ENS             (1UL << 16)

/* ── EMU ────────────────────────────────────────────────────────────────── */
typedef struct {
    uint32_t      RESERVED0[34];
    __I  uint32_t TEMP;                 /* +0x088 */
} EMU_TypeDef;

#define EMU                         ((EMU_TypeDef *)EMU_BASE)
#define EMU_TEMP_MASK               0x7FCUL
#define EMU_TEMP_SHIFT              2

/* ── GPIO ───────────────────────────────────────────────────────────────── */
typedef struct {
    __IO uint32_t CTRL;                 /* +0x00 */
    __IO uint32_t MODEL;                /* +0x04 */
    uint32_t      RESERVED0[1];         /* +0x08 */
    __IO uint32_t MODEH;                /* +0x0C */
    __IO uint32_t DOUT;                 /* +0x10 */
    __I  uint32_t DIN;                  /* +0x14 */
    uint32_t      RESERVED1[6];         /* +0x18..0x2C */
} GPIO_PORT_TypeDef;                    /* 0x30 bytes */

typedef struct {
    __IO uint32_t ROUTEEN;
    __IO uint32_t SCLROUTE;
    __IO uint32_t SDAROUTE;
    uint32_t      RESERVED0[1];
} GPIO_I2CROUTE_TypeDef;

typedef struct {
    __IO uint32_t ROUTEEN;
    __IO uint32_t CC0ROUTE;
    __IO uint32_t CC1ROUTE;
    __IO uint32_t CC2ROUTE;
    __IO uint32_t CDTI0ROUTE;
    __IO uint32_t CDTI1ROUTE;
    __IO uint32_t CDTI2ROUTE;
    uint32_t      RESERVED0[1];
} GPIO_TIMERROUTE_TypeDef;

typedef struct {
    __IO uint32_t ROUTEEN;
    __IO uint32_t CSROUTE;
    __IO uint32_t CTSROUTE;
    __IO uint32_t RTSROUTE;
    __IO uint32_t RXROUTE;
    __IO uint32_t CLKROUTE;
    __IO uint32_t TXROUTE;
    uint32_t      RESERVED0[1];
} GPIO_USARTROUTE_TypeDef;

#define GPIO_P(port)                ((GPIO_PORT_TypeDef *)(GPIO_BASE + (uint32_t)(port) * 0x30UL))
#define GPIO_P_SET(port)            ((GPIO_PORT_TypeDef *)(GPIO_BASE + 0x1000UL + (uint32_t)(port) * 0x30UL))
#define GPIO_P_CLR(port)            ((GPIO_PORT_TypeDef *)(GPIO_BASE + 0x2000UL + (uint32_t)(port) * 0x30UL))

#define GPIO_I2CROUTE(n)            ((GPIO_I2CROUTE_TypeDef *)(GPIO_BASE + 0x490UL + (uint32_t)(n) * 0x10UL))
#define GPIO_TIMERROUTE(n)          ((GPIO_TIMERROUTE_TypeDef *)(GPIO_BASE + 0x57CUL + (uint32_t)(n) * 0x20UL))
#define GPIO_USARTROUTE(n)          ((GPIO_USARTROUTE_TypeDef *)(GPIO_BASE + 0x61CUL + (uint32_t)(n) * 0x20UL))

#define GPIO_ROUTE(port, pin)       (((uint32_t)(port) & 0x3UL) | (((uint32_t)(pin) & 0xFUL) << 16))

#define GPIO_MODE_DISABLED          0x0UL
#define GPIO_MODE_INPUT             0x1UL
#define GPIO_MODE_INPUTPULL         0x2UL
#define GPIO_MODE_PUSHPULL          0x4UL
#define GPIO_MODE_WIREDAND          0x8UL
#define GPIO_MODE_WIREDANDFILTER    0x9UL

#define GPIO_TIMER_ROUTEEN_CC0PEN   (1UL << 0)
#define GPIO_USART_ROUTEEN_CSPEN    (1UL << 0)
#define GPIO_USART_ROUTEEN_RXPEN    (1UL << 2)
#define GPIO_USART_ROUTEEN_CLKPEN   (1UL << 3)
#define GPIO_USART_ROUTEEN_TXPEN    (1UL << 4)
#define GPIO_I2C_ROUTEEN_SCLPEN     (1UL << 0)
#define GPIO_I2C_ROUTEEN_SDAPEN     (1UL << 1)

/* ── TIMER ──────────────────────────────────────────────────────────────── */
typedef struct {
    __IO uint32_t CFG;                  /* +0x00 */
    __IO uint32_t CTRL;                 /* +0x04 */
    __IO uint32_t OC;                   /* +0x08 */
    uint32_t      RESERVED0[1];
    __IO uint32_t OCB;                  /* +0x10 */
    __I  uint32_t ICF;                  /* +0x14 */
    __I  uint32_t ICOF;                 /* +0x18 */
    uint32_t      RESERVED1[1];
} TIMER_CC_TypeDef;                     /* 0x20 bytes */

typedef struct {
    __I  uint32_t IPVERSION;            /* +0x00 */
    __IO uint32_t CFG;                  /* +0x04 */
    __IO uint32_t CTRL;                 /* +0x08 */
    __IO uint32_t CMD;                  /* +0x0C */
    __I  uint32_t STATUS;               /* +0x10 */
    __IO uint32_t IF;                   /* +0x14 */
    __IO uint32_t IEN;                  /* +0x18 */
    __IO uint32_t TOP;                  /* +0x1C */
    __IO uint32_t TOPB;                 /* +0x20 */
    __IO uint32_t CNT;                  /* +0x24 */
    uint32_t      RESERVED0[1];
    __IO uint32_t LOCK;                 /* +0x2C */
    __IO uint32_t EN;                   /* +0x30 */
    uint32_t      RESERVED1[11];
    TIMER_CC_TypeDef CC[3];             /* +0x60 */
} TIMER_TypeDef;

#define TIMER0                      ((TIMER_TypeDef *)TIMER0_BASE)
#define TIMER_EN_EN                 (1UL << 0)
#define TIMER_CMD_START             (1UL << 0)
#define TIMER_CMD_STOP              (1UL << 1)
#define TIMER_STATUS_RUNNING        (1UL << 0)
#define TIMER_STATUS_SYNCBUSY       (1UL << 6)
#define TIMER_CC_CFG_MODE_PWM       3UL
#define TIMER_CC_CTRL_CMOA_CLEAR    (2UL << 8)
#define TIMER_CC_CTRL_COFOA_SET     (3UL << 10)

/* ── USART ──────────────────────────────────────────────────────────────── */
typedef struct {
    __I  uint32_t IPVERSION;            /* +0x00 */
    __IO uint32_t EN;                   /* +0x04 */
    __IO uint32_t CTRL;                 /* +0x08 */
    __IO uint32_t FRAME;                /* +0x0C */
    __IO uint32_t TRIGCTRL;             /* +0x10 */
    __IO uint32_t CMD;                  /* +0x14 */
    __I  uint32_t STATUS;               /* +0x18 */
    __IO uint32_t CLKDIV;               /* +0x1C */
    __I  uint32_t RXDATAX;              /* +0x20 */
    __I  uint32_t RXDATA;               /* +0x24 */
    __I  uint32_t RXDOUBLEX;            /* +0x28 */
    __I  uint32_t RXDOUBLE;             /* +0x2C */
    __I  uint32_t RXDATAXP;             /* +0x30 */
    __I  uint32_t RXDOUBLEXP;           /* +0x34 */
    __IO uint32_t TXDATAX;              /* +0x38 */
    __IO uint32_t TXDATA;               /* +0x3C */
} USART_TypeDef;

#define USART0                      ((USART_TypeDef *)USART0_BASE)
#define USART1                      ((USART_TypeDef *)USART1_BASE)
#define USART_EN_EN                 (1UL << 0)
#define USART_EN_DISABLING          (1UL << 1)
#define USART_CTRL_SYNC             (1UL << 0)
#define USART_CTRL_LOOPBK           (1UL << 1)
#define USART_CTRL_CLKPOL           (1UL << 8)
#define USART_CTRL_CLKPHA           (1UL << 9)
#define USART_CTRL_MSBF             (1UL << 10)
#define USART_FRAME_DATABITS_EIGHT  5UL
#define USART_CMD_RXEN              (1UL << 0)
#define USART_CMD_RXDIS             (1UL << 1)
#define USART_CMD_TXEN              (1UL << 2)
#define USART_CMD_TXDIS             (1UL << 3)
#define USART_CMD_MASTEREN          (1UL << 4)
#define USART_CMD_TXTRIEN           (1UL << 8)
#define USART_CMD_TXTRIDIS          (1UL << 9)
#define USART_CMD_CLEARTX           (1UL << 10)
#define USART_CMD_CLEARRX           (1UL << 11)
#define USART_STATUS_TXC            (1UL << 5)
#define USART_STATUS_TXBL           (1UL << 6)
#define USART_STATUS_RXDATAV        (1UL << 7)

/* ── I2C ────────────────────────────────────────────────────────────────── */
typedef struct {
    __I  uint32_t IPVERSION;            /* +0x00 */
    __IO uint32_t EN;                   /* +0x04 */
    __IO uint32_t CTRL;                 /* +0x08 */
    __IO uint32_t CMD;                  /* +0x0C */
    __I  uint32_t STATE;                /* +0x10 */
    __I  uint32_t STATUS;               /* +0x14 */
    __IO uint32_t CLKDIV;               /* +0x18 */
    __IO uint32_t SADDR;                /* +0x1C */
    __IO uint32_t SADDRMASK;            /* +0x20 */
    __I  uint32_t RXDATA;               /* +0x24 */
    __I  uint32_t RXDOUBLE;             /* +0x28 */
    __I  uint32_t RXDATAP;              /* +0x2C */
    __I  uint32_t RXDOUBLEP;            /* +0x30 */
    __IO uint32_t TXDATA;               /* +0x34 */
    __IO uint32_t TXDOUBLE;             /* +0x38 */
    __IO uint32_t IF;                   /* +0x3C */
    __IO uint32_t IEN;                  /* +0x40 */
} I2C_TypeDef;

#define I2C0                        ((I2C_TypeDef *)I2C0_BASE)
#define I2C0_CLR                    ((I2C_TypeDef *)(I2C0_BASE + 0x2000UL))
#define I2C_EN_EN                   (1UL << 0)
#define I2C_EN_DISABLING            (1UL << 1)
#define I2C_CTRL_AUTOSN             (1UL << 4)
#define I2C_CMD_START               (1UL << 0)
#define I2C_CMD_STOP                (1UL << 1)
#define I2C_CMD_ACK                 (1UL << 2)
#define I2C_CMD_NACK                (1UL << 3)
#define I2C_CMD_ABORT               (1UL << 5)
#define I2C_CMD_CLEARTX             (1UL << 6)
#define I2C_CMD_CLEARPC             (1UL << 7)
#define I2C_STATUS_TXC              (1UL << 6)
#define I2C_STATUS_TXBL             (1UL << 7)
#define I2C_STATUS_RXDATAV          (1UL << 8)
#define I2C_IF_TXC                  (1UL << 3)
#define I2C_IF_RXDATAV              (1UL << 5)
#define I2C_IF_ACK                  (1UL << 6)
#define I2C_IF_NACK                 (1UL << 7)
#define I2C_IF_MSTOP                (1UL << 8)
#define I2C_IF_ARBLOST              (1UL << 9)
#define I2C_IF_BUSERR               (1UL << 10)

/* ── IADC ───────────────────────────────────────────────────────────────── */
typedef struct {
    __IO uint32_t CFG;
    uint32_t      RESERVED0[1];
    __IO uint32_t SCALE;
    __IO uint32_t SCHED;
} IADC_CFG_TypeDef;

typedef struct {
    __I  uint32_t    IPVERSION;         /* +0x000 */
    __IO uint32_t    EN;                /* +0x004 */
    __IO uint32_t    CTRL;              /* +0x008 */
    __IO uint32_t    CMD;               /* +0x00C */
    __IO uint32_t    TIMER;             /* +0x010 */
    __I  uint32_t    STATUS;            /* +0x014 */
    __IO uint32_t    MASKREQ;           /* +0x018 */
    __I  uint32_t    STMASK;            /* +0x01C */
    __IO uint32_t    CMPTHR;            /* +0x020 */
    __IO uint32_t    IF;                /* +0x024 */
    __IO uint32_t    IEN;               /* +0x028 */
    __IO uint32_t    TRIGGER;           /* +0x02C */
    uint32_t         RESERVED0[6];      /* +0x030..0x044 */
    IADC_CFG_TypeDef CFG[2];            /* +0x048..0x064 */
    uint32_t         RESERVED1[2];      /* +0x068..0x06C */
    __IO uint32_t    SINGLEFIFOCFG;     /* +0x070 */
    __I  uint32_t    SINGLEFIFODATA;    /* +0x074 */
    __I  uint32_t    SINGLEFIFOSTAT;    /* +0x078 */
    __I  uint32_t    SINGLEDATA;        /* +0x07C */
    __IO uint32_t    SCANFIFOCFG;       /* +0x080 */
    __I  uint32_t    SCANFIFODATA;      /* +0x084 */
    __I  uint32_t    SCANFIFOSTAT;      /* +0x088 */
    __I  uint32_t    SCANDATA;          /* +0x08C */
    uint32_t         RESERVED2[2];      /* +0x090..0x094 */
    __IO uint32_t    SINGLE;            /* +0x098 */
} IADC_TypeDef;

#define IADC0                       ((IADC_TypeDef *)IADC0_BASE)
#define IADC_EN_EN                  (1UL << 0)
#define IADC_CMD_SINGLESTART        (1UL << 0)
#define IADC_CMD_SINGLEFIFOFLUSH    (1UL << 24)
#define IADC_STATUS_SINGLEFIFODV    (1UL << 8)

/* ── MSC (Memory System Controller — internal flash erase/program) ──────── */
typedef struct {
    __I  uint32_t IPVERSION;            /* +0x000 */
    uint32_t      RESERVED0[1];
    __IO uint32_t READCTRL;             /* +0x008 */
    __IO uint32_t WRITECTRL;            /* +0x00C */
    __IO uint32_t WRITECMD;             /* +0x010 */
    __IO uint32_t ADDRB;                /* +0x014 */
    __IO uint32_t WDATA;                /* +0x018 */
    __I  uint32_t STATUS;               /* +0x01C */
    __IO uint32_t IF;                   /* +0x020 */
    __IO uint32_t IEN;                  /* +0x024 */
    uint32_t      RESERVED1[3];
    __I  uint32_t USERDATASIZE;         /* +0x034 */
    __IO uint32_t CMD;                  /* +0x038 */
    __IO uint32_t LOCK;                 /* +0x03C */
} MSC_TypeDef;

#define MSC                         ((MSC_TypeDef *)MSC_BASE)
#define CMU_CLKEN1_MSC              (1UL << 17)
#define MSC_LOCK_UNLOCK             0x00001B71UL
#define MSC_WRITECTRL_WREN          (1UL << 0)
#define MSC_WRITECMD_ERASEPAGE      (1UL << 1)
#define MSC_WRITECMD_WRITEEND       (1UL << 2)
#define MSC_WRITECMD_CLEARWDATA     (1UL << 12)
#define MSC_STATUS_BUSY             (1UL << 0)
#define MSC_STATUS_LOCKED           (1UL << 1)
#define MSC_STATUS_INVADDR          (1UL << 2)
#define MSC_STATUS_WDATAREADY       (1UL << 3)
#define MSC_STATUS_ERASEABORTED     (1UL << 4)
#define MSC_STATUS_TIMEOUT          (1UL << 6)
#define MSC_STATUS_ERR_MASK         (MSC_STATUS_LOCKED | MSC_STATUS_INVADDR | MSC_STATUS_ERASEABORTED | MSC_STATUS_TIMEOUT)

#endif /* EFR32FG22_H */
