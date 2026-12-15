/**
 * @file ch552.h
 * @brief Minimal WCH CH552 / CH554 SFR and bit definitions for SDCC (mcs51)
 *
 * Register addresses and bit masks match the WCH CH552 datasheet (v1.7) and
 * the official WCH ch554.h header.
 */

#ifndef CH552_H
#define CH552_H

#include <compiler.h>
#include <stdint.h>

/* ── Standard 8052 core SFRs ──────────────────────────────────────────── */

SFR(P0,         0x80);
SFR(SP,         0x81);
SFR(DPL,        0x82);
SFR(DPH,        0x83);
SFR(PCON,       0x87);

SFR(TCON,       0x88);
SBIT(TF1,       0x88, 7);
SBIT(TR1,       0x88, 6);
SBIT(TF0,       0x88, 5);
SBIT(TR0,       0x88, 4);
SBIT(IE1,       0x88, 3);
SBIT(IT1,       0x88, 2);
SBIT(IE0,       0x88, 1);
SBIT(IT0,       0x88, 0);

SFR(TMOD,       0x89);
SFR(TL0,        0x8A);
SFR(TL1,        0x8B);
SFR(TH0,        0x8C);
SFR(TH1,        0x8D);

SFR(P1,         0x90);
SBIT(P1_0,      0x90, 0);
SBIT(P1_1,      0x90, 1);
SBIT(P1_2,      0x90, 2);
SBIT(P1_3,      0x90, 3);
SBIT(P1_4,      0x90, 4);
SBIT(P1_5,      0x90, 5);
SBIT(P1_6,      0x90, 6);
SBIT(P1_7,      0x90, 7);

SFR(P1_MOD_OC,  0x92);  /* 0: push-pull / floating input; 1: open-drain */
SFR(P1_DIR_PU,  0x93);  /* with OC=0: 1=push-pull out, 0=hi-Z in; with OC=1: 1=pull-up */

SFR(P3,         0xB0);
SBIT(P3_0,      0xB0, 0);
SBIT(P3_1,      0xB0, 1);
SBIT(P3_2,      0xB0, 2);
SBIT(P3_3,      0xB0, 3);
SBIT(P3_4,      0xB0, 4);
SBIT(P3_5,      0xB0, 5);
SBIT(P3_6,      0xB0, 6);
SBIT(P3_7,      0xB0, 7);

SFR(P3_MOD_OC,  0x96);
SFR(P3_DIR_PU,  0x97);

SFR(IE,         0xA8);
SBIT(EA,        0xA8, 7);
SBIT(E_DIS,     0xA8, 6);
SBIT(ET2,       0xA8, 5);
SBIT(ES,        0xA8, 4);
SBIT(ET1,       0xA8, 3);
SBIT(EX1,       0xA8, 2);
SBIT(ET0,       0xA8, 1);
SBIT(EX0,       0xA8, 0);

SFR(IP,         0xB8);

SFR(T2CON,      0xC8);
SBIT(TF2,       0xC8, 7);
SBIT(EXF2,      0xC8, 6);
SBIT(RCLK,      0xC8, 5);
SBIT(TCLK,      0xC8, 4);
SBIT(EXEN2,     0xC8, 3);
SBIT(TR2,       0xC8, 2);
SBIT(C_T2,      0xC8, 1);
SBIT(CP_RL2,    0xC8, 0);

SFR(T2MOD,      0xC9);
#define bTMR_CLK    0x80    /* 1: fastest clock (Fsys) for timers with bTx_CLK=1 */
#define bT2_CLK     0x40    /* 0: Fsys/12; 1: Fsys/4 (bTMR_CLK=0) or Fsys (bTMR_CLK=1) */
#define bT1_CLK     0x20
#define bT0_CLK     0x10

SFR(RCAP2L,     0xCA);
SFR(RCAP2H,     0xCB);
SFR(TL2,        0xCC);
SFR(TH2,        0xCD);

SFR(PSW,        0xD0);
SFR(ACC,        0xE0);
SFR(B,          0xF0);

/* ── CH552 system & clock SFRs ────────────────────────────────────────── */

SFR(SAFE_MOD,   0xA1);  /* write 0x55 then 0xAA to unlock safe-mode registers */
SFR(CHIP_ID,    0xA1);  /* read-only chip id (0x52 on CH552) */
SFR(GLOBAL_CFG, 0xB1);
#define bBOOT_LOAD      0x20
#define bSW_RESET       0x10
#define bCODE_WE        0x08
#define bDATA_WE        0x04
#define bLDO3V3_OFF     0x02
#define bWDOG_EN        0x01

SFR(CLOCK_CFG,  0xB9);
#define bOSC_EN_INT     0x80
#define bOSC_EN_XT      0x40
#define bWDOG_IF_TO     0x20
#define bROM_CLK_FAST   0x10
#define MASK_SYS_CK_SEL 0x07
/* Internal PLL 96 MHz -> Fsys divider: 0x06 = 24 MHz, 0x05 = 16 MHz, 0x04 = 12 MHz */
#define SYS_CK_24MHZ    0x06
#define SYS_CK_16MHZ    0x05
#define SYS_CK_12MHZ    0x04

SFR(PIN_FUNC,   0xC6);
SFR(WDOG_COUNT, 0xFF);

/* Extended interrupt enable (bit-addressable at 0xE8) */
SFR(IE_EX,      0xE8);
SBIT(IE_WDOG,   0xE8, 7);
SBIT(IE_GPIO,   0xE8, 6);
SBIT(IE_PWMX,   0xE8, 5);
SBIT(IE_UART1,  0xE8, 4);
SBIT(IE_ADC,    0xE8, 3);
SBIT(IE_USB,    0xE8, 2);
SBIT(IE_TKEY,   0xE8, 1);
SBIT(IE_SPI0,   0xE8, 0);

SFR(IP_EX,      0xE9);

/* ── CH552 USB device controller SFRs ─────────────────────────────────── */

SFR(UDEV_CTRL,  0xD1);
#define bUD_PD_DIS      0x80    /* 1: disable internal 15k D+/D- pulldowns */
#define bUD_DP_PIN      0x20
#define bUD_DM_PIN      0x10
#define bUD_LOW_SPEED   0x04
#define bUD_GP_BIT      0x02
#define bUD_PORT_EN     0x01    /* 1: enable USB physical transceiver */

SFR(UEP1_CTRL,  0xD2);
SFR(UEP1_T_LEN, 0xD3);
SFR(UEP2_CTRL,  0xD4);
SFR(UEP2_T_LEN, 0xD5);
SFR(UEP3_CTRL,  0xD6);
SFR(UEP3_T_LEN, 0xD7);

SFR(USB_INT_FG, 0xD8);
SBIT(U_IS_NAK,      0xD8, 7);
SBIT(U_TOG_OK,      0xD8, 6);
SBIT(U_SIE_FREE,    0xD8, 5);
SBIT(UIF_FIFO_OV,   0xD8, 4);
SBIT(UIF_SUSPEND,   0xD8, 2);
SBIT(UIF_TRANSFER,  0xD8, 1);
SBIT(UIF_BUS_RST,   0xD8, 0);

SFR(USB_INT_ST, 0xD9);
#define bUIS_IS_NAK     0x80
#define bUIS_TOG_OK     0x40
#define MASK_UIS_TOKEN  0x30
#define UIS_TOKEN_OUT   0x00
#define UIS_TOKEN_SOF   0x10
#define UIS_TOKEN_IN    0x20
#define UIS_TOKEN_SETUP 0x30
#define MASK_UIS_ENDP   0x0F

SFR(USB_MIS_ST, 0xDA);
#define bUMS_SIE_FREE   0x20
#define bUMS_R_FIFO_RDY 0x10
#define bUMS_BUS_RESET  0x08
#define bUMS_SUSPEND    0x04

SFR(USB_RX_LEN, 0xDB);
SFR(UEP0_CTRL,  0xDC);
SFR(UEP0_T_LEN, 0xDD);
SFR(UEP4_CTRL,  0xDE);
SFR(UEP4_T_LEN, 0xDF);

SFR(USB_INT_EN, 0xE1);
#define bUIE_DEV_SOF    0x80
#define bUIE_DEV_NAK    0x40
#define bUIE_FIFO_OV    0x10
#define bUIE_SUSPEND    0x04
#define bUIE_TRANSFER   0x02
#define bUIE_BUS_RST    0x01

SFR(USB_CTRL,   0xE2);
#define bUC_HOST_MODE   0x80
#define bUC_LOW_SPEED   0x40
#define bUC_DEV_PU_EN   0x20    /* enable device mode + internal D+ pull-up */
#define bUC_INT_BUSY    0x08    /* auto-NAK while UIF_TRANSFER is set */
#define bUC_RESET_SIE   0x04
#define bUC_CLR_ALL     0x02
#define bUC_DMA_EN      0x01

SFR(USB_DEV_AD, 0xE3);
#define MASK_USB_ADDR   0x7F

SFR(UEP2_DMA_L, 0xE4);
SFR(UEP2_DMA_H, 0xE5);
SFR16(UEP2_DMA, 0xE4);

SFR(UEP3_DMA_L, 0xE6);
SFR(UEP3_DMA_H, 0xE7);
SFR16(UEP3_DMA, 0xE6);

SFR(UEP4_1_MOD, 0xEA);
#define bUEP1_RX_EN     0x80
#define bUEP1_TX_EN     0x40
#define bUEP1_BUF_MOD   0x10
#define bUEP4_RX_EN     0x08
#define bUEP4_TX_EN     0x04

SFR(UEP2_3_MOD, 0xEB);
#define bUEP3_RX_EN     0x80
#define bUEP3_TX_EN     0x40
#define bUEP3_BUF_MOD   0x10
#define bUEP2_RX_EN     0x08
#define bUEP2_TX_EN     0x04
#define bUEP2_BUF_MOD   0x01

SFR(UEP0_DMA_L, 0xEC);
SFR(UEP0_DMA_H, 0xED);
SFR16(UEP0_DMA, 0xEC);

SFR(UEP1_DMA_L, 0xEE);
SFR(UEP1_DMA_H, 0xEF);
SFR16(UEP1_DMA, 0xEE);

/* Endpoint control bits (UEPn_CTRL) */
#define bUEP_R_TOG      0x80
#define bUEP_T_TOG      0x40
#define bUEP_AUTO_TOG   0x10
#define MASK_UEP_R_RES  0x0C
#define UEP_R_RES_ACK   0x00
#define UEP_R_RES_TOUT  0x04
#define UEP_R_RES_NAK   0x08
#define UEP_R_RES_STALL 0x0C
#define MASK_UEP_T_RES  0x03
#define UEP_T_RES_ACK   0x00
#define UEP_T_RES_TOUT  0x01
#define UEP_T_RES_NAK   0x02
#define UEP_T_RES_STALL 0x03

/* ── Interrupt vector numbers ─────────────────────────────────────────── */

#define INT_NO_INT0     0
#define INT_NO_TMR0     1
#define INT_NO_INT1     2
#define INT_NO_TMR1     3
#define INT_NO_UART0    4
#define INT_NO_TMR2     5
#define INT_NO_SPI0     6
#define INT_NO_TKEY     7
#define INT_NO_USB      8
#define INT_NO_ADC      9
#define INT_NO_UART1    10
#define INT_NO_PWMX     11
#define INT_NO_GPIO     12
#define INT_NO_WDOG     13

/* WCH factory ROM USB bootloader entry address on CH552 (16 KB flash) */
#define BOOT_LOAD_ADDR  0x3800

#endif /* CH552_H */
