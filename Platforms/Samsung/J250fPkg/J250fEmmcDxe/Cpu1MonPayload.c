/** @file
  Freestanding ARM32 CPU1 monitor payload for MSM8917 (J250F).
  Compiled to flat binary at 0xD8008000 (Upper RAM Reserved, MMU off)
  and embedded into J250fCpu1MonPayload.h.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <stdint.h>
#include <Protocol/J250fButtonState.h>
#include <Protocol/J250fFrameBuffer.h>
#include <Protocol/J250fDisplayOwnership.h>
#include "J250fSdccTrace.h"
#define J250F_CPU1_PAYLOAD
#include "J250fDvfs.h"

#define CPU1_MAILBOX_MAGIC 0x43505531U /* "CPU1" */
#define CPU1_CRASH_BASE    0xD8001100U
#define CPU1_LOG_BASE      0xD8002000U
#define CPU1_LOG_MAGIC     0x43314C47U /* "C1LG" */
#define CPU1_LOG_MAX       120U

#define WIN81_BUGCHECK_RVA             0x001DF780U
#define WIN81_KE_TICK_COUNT_RVA        0x00239B80U
#define WIN81_KE_NUMBER_PROCESSORS_RVA 0x0023A0E3U
#define WIN81_PS_INITIAL_PROCESS_RVA   0x0023AF1CU

/* Static DMA buffers in Upper RAM Reserved (uncached while CPU1 MMU is off) */
#define DMA_QH_BASE        0xD8004000U
#define DMA_TD_IN_BASE     0xD8005000U
#define DMA_TD_OUT_BASE    0xD8005040U
#define DMA_BUF_BASE       0xD8006000U
#define INPUT_MAILBOX_ADDR 0xD8007000U

/* Physical button polling (TLMM GPIOs + SPMI PMIC PON_INT_RT_STS) */
#define TLMM_BASE          0x01000000U
#define GPIO_VOL_UP        127U
#define GPIO_HOME          128U
#define SPMI_BASE          0x02000000U
#define PMIC_ARB_V2        0x20010000U
#define PON_CHANNEL_MISSING 256U
#define PON_PS_HOLD_TYPE    0x5AU
#define PON_PS_HOLD_ENABLE  0x5BU
#define PON_RESTART_REASON  0x8FU
#define PS_HOLD             0x004AB000U
#define IMEM_RESTART_REASON 0x0860065CU
#define IMEM_RECOVERY       0x77665502U
#define PON_HARD_RESET      7U
#define PON_RESET_ENABLE    0x80U
#define PON_RECOVERY        (1U << 2)

/* MSM8917 ChipIdea USB2 controller */
#define USB_BASE     0x078DB000U
#define USBCMD       0x140U
#define USBSTS       0x144U
#define USBINTR      0x148U
#define DEVICEADDR   0x154U
#define ENDPOINTLIST 0x158U
#define ULPI         0x170U
#define PORTSC       0x184U
#define GENCONFIG2   0x0A0U
#define USBMODE      0x1A8U
#define SETUPSTAT    0x1ACU
#define EPPRIME      0x1B0U
#define EPFLUSH      0x1B4U
#define EPCOMPLETE   0x1BCU
#define EPCTRL0      0x1C0U

#define STS_RESET       (1U << 6)
#define STS_PORT_CHANGE (1U << 2)
#define STS_USB         1U
#define STS_ERROR       (1U << 1)
#define CMD_RUN         1U
#define CMD_RESET       2U
#define CMD_TRIPWIRE    (1U << 13)
#define CMD_ITC         (1U << 19)
#define CMD_SESSVALID   (1U << 25)
#define QH_IOS          (1U << 15)
#define QH_ZLT          (1U << 29)
#define TD_ACTIVE       (1U << 7)
#define TD_IOC          (1U << 15)
#define TD_TERMINATE    1U
#define RX0             1U
#define TX0             (1U << 16)

/* MSM8917 APCS Watchdog (qcom,wdt@b017000) */
#define WDT0_RST  0x0B017004U
#define WDT0_EN   0x0B017008U
#define WDT0_STS  0x0B01700CU
#define WDT0_BARK 0x0B017010U
#define WDT0_BITE 0x0B017014U

/* Vendor requests */
#define REQ_PING        0x80U
#define REQ_SET_ADDR    0x81U
#define REQ_MEM_READ    0x82U
#define REQ_MEM_WRITE   0x83U
#define REQ_CPU1_STATUS 0x90U
#define REQ_CPU1_WDT    0x91U
#define REQ_REBOOT_RECOVERY 0x92U
#define REQ_USB_WINDOWS 0x93U
/* Reserved navigation mailbox +0x100, separate from key event counters. */
#define USB_OWNER 0xD8053100U
#define USB_MONITOR 0x314E4F4DU
#define USB_ARMED 0x314D5241U
#define USB_RELEASED 0x314E4655U
#define USB_RETURNED 0x314B4342U /* BCK1: Windows has withdrawn UFN0 */
#define USB_WATCH    (USB_OWNER + 4U)
#define USB_WAITING  0x54494157U /* WAIT */
#define USB_LIVE     0x4556494CU /* LIVE */
#define USB_TIMEOUT  0x454D4954U /* TIME */

/* A host-assigned address ends the startup watchdog permanently, including
 * across idle, suspend and later disconnect. Never acknowledge Windows IRQs. */
static uint32_t usb_watch_state(uint32_t elapsed, uint32_t hz, uint32_t addr) {
  if (addr >> 25) return USB_LIVE;
  return elapsed >= 60U * hz ? USB_TIMEOUT : USB_WAITING;
}

typedef struct {
  uint32_t Magic;      /* 0x00 */
  uint32_t Version;    /* 0x04 */
  uint32_t State;      /* 0x08 */
  uint32_t Mpidr;      /* 0x0C */
  uint32_t Cpsr;       /* 0x10 */
  uint32_t Sctlr;      /* 0x14 */
  uint32_t Heartbeat;  /* 0x18 */
  uint32_t CntpctLo;   /* 0x1C */
  uint32_t CntpctHi;   /* 0x20 */
  uint32_t UsbHandoff; /* 0x24 */
  uint32_t UsbState;   /* 0x28 */
  uint32_t UsbResets;  /* 0x2C */
  uint32_t UsbSetups;  /* 0x30 */
  uint32_t WdtEn;      /* 0x34 */
  uint32_t WdtSts;     /* 0x38 */
  uint32_t KernelBase; /* 0x3C */
} CPU1_MAILBOX;

typedef struct {
  uint32_t CntpctLo;
  uint32_t Tag;
  uint32_t Arg0;
  uint32_t Arg1;
  uint32_t Arg2;
  uint32_t Arg3;
} CPU1_LOG_ENTRY;

typedef struct {
  uint32_t       Magic;
  uint32_t       Count;
  uint32_t       Dropped;
  uint32_t       Reserved;
  CPU1_LOG_ENTRY Entries[CPU1_LOG_MAX];
} CPU1_LOG;

typedef struct __attribute__((packed)) {
  uint8_t  Type;
  uint8_t  Request;
  uint16_t Value;
  uint16_t Index;
  uint16_t Length;
} USB_SETUP;

typedef struct {
  volatile uint32_t Config;
  volatile uint32_t Current;
  volatile uint32_t Next;
  volatile uint32_t Info;
  volatile uint32_t Page[5];
  volatile uint32_t Reserved0;
  volatile uint8_t  Setup[8];
  volatile uint32_t Reserved[4];
} USB_QH;

typedef struct {
  volatile uint32_t Next;
  volatile uint32_t Info;
  volatile uint32_t Page[5];
  volatile uint32_t Reserved;
} USB_TD;

void cpu1_main(volatile CPU1_MAILBOX *mbox);
int cpu1_service_sdcc_power(uint32_t counter_hz);
void cpu1_sample_battery(uint32_t counter_hz);
void cpu1_trace_sdcc_commands(uint32_t tick, uint32_t counter_hz);

__attribute__((section(".text.entry"), naked))
void _start(volatile CPU1_MAILBOX *mbox) {
  __asm__ volatile(
    "cpsid aif\n"
    "add sp, r0, #0x3000\n"
    "b cpu1_main\n"
  );
}

static inline uint32_t mmio_read(uint32_t addr) {
  return *(volatile uint32_t *)addr;
}

static inline void mmio_write(uint32_t addr, uint32_t val) {
  *(volatile uint32_t *)addr = val;
}

static inline void dsb_sy(void) {
  __asm__ volatile("dsb sy" ::: "memory");
}

static int display_debug_range_allowed(uint32_t address, uint32_t length, int write) {
  const volatile J250_DISPLAY_HANDOFF *h =
    (const volatile void *)(uintptr_t)J250_DISPLAY_HANDOFF_ADDRESS;
  /* A diagnostic USB request must not race a Windows display owner or
     overwrite the protocol itself. Recheck at the OUT completion too. */
  return J250DisplayDebugRangeAllowed(h, address, length, write);
}

static void trace_sdcc(uint32_t now, uint32_t counter_hz, uint32_t force) {
  volatile uint32_t *trace = (volatile uint32_t *)J250F_SDCC_TRACE_BASE;
  uint32_t count = trace[1];
  uint32_t power = 0, clock = 0, signal = 0;
  static uint32_t next;

  if (!force && (int32_t)(now - next) < 0 && count != 0)
    return;
  next = now + counter_hz / 1000U;
  if (count >= J250F_SDCC_TRACE_MAX)
    return;

  /* Do not touch the SDCC register windows while the AHB branch is gated. */
  if (!(mmio_read(0x0184201CU) & (1U << 31))) {
    power = (1U << 31) | (mmio_read(0x078240DCU) & 0xFU)
          | ((mmio_read(0x078240E8U) & 0xFU) << 4)
          | (mmio_read(0x07824928U) & 0xFF00U);
    clock = mmio_read(0x0782492CU);
    signal = mmio_read(0x07824938U);
  }
  volatile uint32_t *entry = trace + 4 + count * 4U;
  if (count && entry[-3] == power && entry[-2] == clock && entry[-1] == signal)
    return;
  entry[0] = now;
  entry[1] = power;
  entry[2] = clock;
  entry[3] = signal;
  trace[2] = counter_hz;
  dsb_sy();
  trace[1] = count + 1U;
  trace[0] = J250F_SDCC_TRACE_MAGIC;
}

static void display_scanline(uint32_t row) {
  volatile const uint32_t *source = (const void *)(uintptr_t)
    (J250F_SHADOW_BASE + row * J250F_SHADOW_WIDTH * 4U);
  volatile uint8_t *panel = (void *)(uintptr_t)
    (J250F_PANEL_BASE + row * J250F_SHADOW_WIDTH * 3U);
  for (uint32_t x = 0; x < J250F_SHADOW_WIDTH; ++x) {
    uint32_t pixel = source[x];
    panel[0] = (uint8_t)pixel;
    panel[1] = (uint8_t)(pixel >> 8);
    panel[2] = (uint8_t)(pixel >> 16);
    panel += 3;
  }
}

static void log_event(uint32_t tag, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
  volatile CPU1_LOG *log = (volatile CPU1_LOG *)CPU1_LOG_BASE;
  uint32_t lo, hi;
  if (log->Magic != CPU1_LOG_MAGIC) {
    log->Magic = CPU1_LOG_MAGIC;
    log->Count = 0;
    log->Dropped = 0;
    log->Reserved = 0;
  }
  __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(lo), "=r"(hi));
  (void)hi;
  if (log->Count < CPU1_LOG_MAX) {
    uint32_t idx = log->Count;
    log->Entries[idx].CntpctLo = lo;
    log->Entries[idx].Tag = tag;
    log->Entries[idx].Arg0 = a0;
    log->Entries[idx].Arg1 = a1;
    log->Entries[idx].Arg2 = a2;
    log->Entries[idx].Arg3 = a3;
    log->Count = idx + 1U;
  } else {
    log->Dropped++;
  }
  dsb_sy();
}

static void zero_mem(volatile void *dst, uint32_t len) {
  volatile uint8_t *p = (volatile uint8_t *)dst;
  for (uint32_t i = 0; i < len; i++) {
    p[i] = 0;
  }
}

static void copy_mem(volatile void *dst, const volatile void *src, uint32_t len) {
  volatile uint8_t *d = (volatile uint8_t *)dst;
  const volatile uint8_t *s = (const volatile uint8_t *)src;
  for (uint32_t i = 0; i < len; i++) {
    d[i] = s[i];
  }
}

static const uint8_t kDevDesc[] = {
  18, 1, 0x00, 0x02, 0, 0, 0, 64,
  0x09, 0x12, 0x19, 0x89, 0x02, 0x00, 1, 2, 3, 1
};

static const uint8_t kCfgDesc[] = {
  9, 2, 18, 0, 1, 1, 0, 0x80, 50,
  9, 4, 0, 0, 0, 0xFF, 0x00, 0x00, 0
};

static const uint8_t kStr0[] = {4, 3, 0x09, 0x04};
static const uint8_t kStr1[] = {16, 3, 'S',0,'a',0,'m',0,'s',0,'u',0,'n',0,'g',0};
static const uint8_t kStr2[] = {16, 3, 'C',0,'P',0,'U',0,'1',0,'M',0,'O',0,'N',0};
static const uint8_t kStr3[] = {16, 3, 'C',0,'P',0,'U',0,'1',0,'M',0,'O',0,'N',0};
static const uint8_t kMsOsStr[] = {
  18, 3, 'M',0,'S',0,'F',0,'T',0,'1',0,'0',0,'0',0, 0x20, 0x00
};
static const uint8_t kMsCompat[] = {
  40,0,0,0, 0,1, 4,0, 1, 0,0,0,0,0,0,0,
  0, 1, 'W','I','N','U','S','B',0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0
};

static uint32_t g_cur_addr = 0;
static uint8_t g_rx_pending = 0;
static uint8_t g_need_status_out = 0;
enum { REQUEST_RECOVERY = 1, REQUEST_WINDOWS = 2 };
static uint8_t g_action_pending;

#define BOOT_FLAGS 0xA7FFF004U
#define HOME_DEBUG (1U << 5) /* J250F_BREADCRUMB_USB_DEBUG */

static int usb_should_release(int action, uint32_t automatic) {
  if (mmio_read(USB_OWNER) != USB_ARMED || g_action_pending) return 0;
  if (action == REQUEST_WINDOWS) return 1;
  if (!automatic) return 0;
  /* ChipIdea clears ADRA (bit 24) after SET_ADDRESS status completes. */
  uint32_t addr = mmio_read(USB_BASE + DEVICEADDR);
  return (addr >> 25) && !(addr & (1U << 24));
}
static USB_SETUP g_rx_setup;

static void usb_prime(uint32_t ep_bit, volatile USB_TD *td, uint32_t len, uint32_t buf) {
  volatile USB_QH *qh = (volatile USB_QH *)DMA_QH_BASE;
  uint32_t idx = (ep_bit == TX0) ? 1U : 0U;

  td->Next = TD_TERMINATE;
  td->Info = ((len & 0x7FFFU) << 16) | TD_IOC | TD_ACTIVE;
  td->Page[0] = buf;
  td->Page[1] = (buf + 0x1000U) & ~0xFFFU;
  td->Page[2] = 0;
  td->Page[3] = 0;
  td->Page[4] = 0;

  qh[idx].Next = (uint32_t)(uintptr_t)td;
  qh[idx].Info = 0;
  dsb_sy();
  mmio_write(USB_BASE + EPPRIME, ep_bit);
}

static void usb_send_ep0(const volatile void *data, uint32_t len, uint16_t max_len) {
  volatile uint8_t *buf = (volatile uint8_t *)DMA_BUF_BASE;
  volatile USB_TD *td_in = (volatile USB_TD *)DMA_TD_IN_BASE;

  if (len > max_len) len = max_len;
  if (len > 512U) len = 512U;
  if (data != (const volatile void *)0 && len > 0U) copy_mem(buf, data, len);
  usb_prime(TX0, td_in, len, DMA_BUF_BASE);
  if (len > 0) g_need_status_out = 1;
}

static void usb_stall_ep0(void) {
  uint32_t v = mmio_read(USB_BASE + EPCTRL0);
  mmio_write(USB_BASE + EPCTRL0, v | (1U << 16) | 1U);
}

static int usb_reset_bus(volatile CPU1_MAILBOX *mbox) {
  volatile USB_QH *qh = (volatile USB_QH *)DMA_QH_BASE;

  mmio_write(USB_BASE + DEVICEADDR, 0);
  mmio_write(USB_BASE + SETUPSTAT, mmio_read(USB_BASE + SETUPSTAT));
  mmio_write(USB_BASE + EPCOMPLETE, mmio_read(USB_BASE + EPCOMPLETE));
  for (uint32_t n=0; mmio_read(USB_BASE + EPPRIME) != 0; ++n)
    if (n >= 100000U) return 0;
  mmio_write(USB_BASE + EPFLUSH, 0xFFFFFFFFU);
  for (uint32_t n=0; mmio_read(USB_BASE + EPFLUSH) != 0; ++n)
    if (n >= 100000U) return 0;

  zero_mem(qh, 2U * sizeof(USB_QH));
  qh[0].Config = (64U << 16) | QH_IOS | QH_ZLT;
  qh[0].Next = TD_TERMINATE;
  qh[1].Config = (64U << 16) | QH_ZLT;
  qh[1].Next = TD_TERMINATE;
  dsb_sy();

  g_rx_pending = 0;
  g_need_status_out = 0;
  g_action_pending = 0;
  mbox->UsbResets++;
  log_event(0x52425355U /* "USBR" */, mbox->UsbResets, mmio_read(USB_BASE + USBSTS), mmio_read(USB_BASE + PORTSC), 0U);
  return 1;
}

static int ulpi_write(uint8_t reg, uint8_t val) {
  uint32_t t;
  mmio_write(USB_BASE + ULPI, (1U << 30) | (1U << 29) | ((uint32_t)reg << 16) | val);
  for (t = 0; t < 200000U && (mmio_read(USB_BASE + ULPI) & (1U << 30)); t++) {}
  return t < 200000U;
}

static int usb_init(volatile CPU1_MAILBOX *mbox) {
  uint32_t t;
  mbox->UsbState = 1;
  if ((mmio_read(0x01841004U) | mmio_read(0x01841008U)) & (1U << 31))
    return 0;
  mmio_write(USB_BASE + USBINTR, 0);
  mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) & ~CMD_RUN);
  dsb_sy();
  mmio_write(USB_BASE + USBCMD, CMD_ITC | CMD_RESET);
  for (t = 0; t < 200000U && (mmio_read(USB_BASE + USBCMD) & CMD_RESET); t++) {}
  if (t == 200000U) { mbox->UsbState = 3; return 0; }

  mmio_write(USB_BASE + PORTSC, 0x80000000U);
  if (!ulpi_write(0x97U, 0x03U)) { mbox->UsbState = 4; return 0; }
  mmio_write(USB_BASE + GENCONFIG2, mmio_read(USB_BASE + GENCONFIG2) | (1U << 7));
  mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) | CMD_SESSVALID);
  mmio_write(USB_BASE + 0x090U, 0U);
  mmio_write(USB_BASE + 0x098U, 8U);
  mmio_write(USB_BASE + USBMODE, 2U);

  if (!usb_reset_bus(mbox)) { mbox->UsbState = 5; return 0; }
  mmio_write(USB_BASE + ENDPOINTLIST, DMA_QH_BASE);
  mmio_write(USB_BASE + USBSTS, 0xFFFFFFFFU);
  mmio_write(USB_BASE + USBINTR, 0U);
  mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) | CMD_ITC | CMD_RUN);
  mbox->UsbState = 2;
  log_event(0x49425355U /* "USBI" */, mmio_read(USB_BASE + USBMODE), mmio_read(USB_BASE + PORTSC), mmio_read(USB_BASE + USBSTS), 0U);
  return 1;
}

static void handle_setup(volatile CPU1_MAILBOX *mbox, const USB_SETUP *s) {
  volatile uint8_t *buf = (volatile uint8_t *)DMA_BUF_BASE;
  volatile USB_TD *td_out = (volatile USB_TD *)DMA_TD_OUT_BASE;

  mbox->UsbSetups++;

  if ((s->Type & 0x60U) == 0x00U) {
    switch (s->Request) {
    case 0: /* GET_STATUS */
      buf[0] = 0;
      buf[1] = 0;
      usb_send_ep0(buf, 2, s->Length);
      return;
    case 5: /* SET_ADDRESS */
      mmio_write(USB_BASE + DEVICEADDR, ((uint32_t)(s->Value & 0x7FU) << 25) | (1U << 24));
      usb_send_ep0(0, 0, 0);
      return;
    case 6: /* GET_DESCRIPTOR */
      switch (s->Value >> 8) {
      case 1: usb_send_ep0(kDevDesc, sizeof(kDevDesc), s->Length); return;
      case 2: usb_send_ep0(kCfgDesc, sizeof(kCfgDesc), s->Length); return;
      case 3:
        switch (s->Value & 0xFFU) {
        case 0: usb_send_ep0(kStr0, sizeof(kStr0), s->Length); return;
        case 1: usb_send_ep0(kStr1, sizeof(kStr1), s->Length); return;
        case 2: usb_send_ep0(kStr2, sizeof(kStr2), s->Length); return;
        case 3: usb_send_ep0(kStr3, sizeof(kStr3), s->Length); return;
        case 0xEE: usb_send_ep0(kMsOsStr, sizeof(kMsOsStr), s->Length); return;
        default: usb_stall_ep0(); return;
        }
      default:
        usb_stall_ep0();
        return;
      }
    case 9: /* SET_CONFIGURATION */
      usb_send_ep0(0, 0, 0);
      return;
    default:
      usb_stall_ep0();
      return;
    }
  }

  /* MS OS WinUSB descriptor */
  if (s->Request == 0x20U && (s->Type & 0x80U) && s->Index == 4U) {
    usb_send_ep0(kMsCompat, sizeof(kMsCompat), s->Length);
    return;
  }

  /* Vendor OUT with data phase */
  if (s->Request >= 0x80U) {
    log_event(0x43425355U /* "USBC" */, s->Request, s->Value, s->Length, g_cur_addr);
  }
  if ((s->Type & 0x80U) == 0U && s->Length > 0U && s->Length <= 512U &&
      (s->Request == REQ_SET_ADDR || s->Request == REQ_MEM_WRITE)) {
    if (s->Request == REQ_MEM_WRITE &&
        !display_debug_range_allowed(g_cur_addr, s->Length, 1)) {
      usb_stall_ep0();
      return;
    }
    g_rx_setup = *s;
    g_rx_pending = 1;
    usb_prime(RX0, td_out, s->Length, DMA_BUF_BASE);
    return;
  }

  switch (s->Request) {
  case REQ_PING: {
    static const char tag[8] = {'C','P','U','1','M','O','N',0};
    usb_send_ep0(tag, 8, s->Length);
    return;
  }
  case REQ_MEM_READ: {
    uint32_t n = s->Length;
    if (n > 512U) n = 512U;
    if (!display_debug_range_allowed(g_cur_addr, n, 0)) {
      usb_stall_ep0();
      return;
    }
    if ((g_cur_addr & 3U) == 0U && (n & 3U) == 0U) {
      volatile uint32_t *d = (volatile uint32_t *)DMA_BUF_BASE;
      volatile const uint32_t *src = (volatile const uint32_t *)(uintptr_t)g_cur_addr;
      for (uint32_t i = 0; i < (n >> 2); i++) d[i] = src[i];
    } else {
      volatile uint8_t *d = (volatile uint8_t *)DMA_BUF_BASE;
      volatile const uint8_t *src = (volatile const uint8_t *)(uintptr_t)g_cur_addr;
      for (uint32_t i = 0; i < n; i++) d[i] = src[i];
    }
    usb_send_ep0(0, n, s->Length); /* already in DMA_BUF_BASE if we skip copy */
    return;
  }
  case REQ_CPU1_STATUS:
    copy_mem(buf, mbox, sizeof(CPU1_MAILBOX));
    copy_mem(buf + sizeof(CPU1_MAILBOX), (const void *)CPU1_CRASH_BASE, 56U);
    usb_send_ep0((const void *)0, sizeof(CPU1_MAILBOX) + 56U, s->Length);
    return;
  case REQ_CPU1_WDT:
    if (s->Value == 0U) {
      mmio_write(WDT0_EN, 0U);
    } else if (s->Value == 1U) {
      mmio_write(WDT0_RST, 1U);
    }
    dsb_sy();
    usb_send_ep0(0, 0, 0);
    return;
  case REQ_USB_WINDOWS:
    if (s->Type != 0x40U || s->Value != 0x5750U || s->Index || s->Length ||
        mmio_read(USB_OWNER) != USB_ARMED) {
      usb_stall_ep0();
      return;
    }
    g_action_pending = REQUEST_WINDOWS;
    usb_send_ep0(0, 0, 0);
    return;
  case REQ_REBOOT_RECOVERY:
    if (s->Type != 0x40U || s->Value != 0U || s->Index != 0U ||
        s->Length != 0U || (mbox->KernelBase == 0U &&
        (mmio_read(0xA7FFF000U) != 0x3142524AU || mmio_read(0xA7FFF04CU) == 0U))) {
      usb_stall_ep0();
      return;
    }
    g_action_pending = REQUEST_RECOVERY;
    usb_send_ep0(0, 0, 0);
    return;
  default:
    usb_stall_ep0();
    return;
  }
}

static int usb_poll(volatile CPU1_MAILBOX *mbox) {
  uint32_t sts = mmio_read(USB_BASE + USBSTS);
  uint32_t setup_stat;
  uint32_t comp;
  volatile USB_QH *qh = (volatile USB_QH *)DMA_QH_BASE;
  volatile USB_TD *td_in = (volatile USB_TD *)DMA_TD_IN_BASE;
  volatile USB_TD *td_out = (volatile USB_TD *)DMA_TD_OUT_BASE;

  if (sts & (STS_RESET | STS_PORT_CHANGE | STS_USB | STS_ERROR)) {
    mmio_write(USB_BASE + USBSTS, sts);
    if (sts & STS_RESET) {
      usb_reset_bus(mbox);
    }
  }

  comp = mmio_read(USB_BASE + EPCOMPLETE);
  if (comp != 0U) {
    mmio_write(USB_BASE + EPCOMPLETE, comp);
    if ((comp & RX0) && g_rx_pending) {
      g_rx_pending = 0;
      uint32_t len = g_rx_setup.Length;
      if (g_rx_setup.Request == REQ_SET_ADDR && (len == 4U || len == 8U)) {
        const volatile uint32_t *w = (const volatile uint32_t *)DMA_BUF_BASE;
        g_cur_addr = w[0];
      } else if (g_rx_setup.Request == REQ_MEM_WRITE) {
        if (!display_debug_range_allowed(g_cur_addr, len, 1)) {
          usb_stall_ep0();
          return 0;
        }
        if ((g_cur_addr & 3U) == 0U && (len & 3U) == 0U) {
          volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)g_cur_addr;
          const volatile uint32_t *src = (const volatile uint32_t *)DMA_BUF_BASE;
          for (uint32_t i = 0; i < (len >> 2); i++) dst[i] = src[i];
        } else {
          volatile uint8_t *dst = (volatile uint8_t *)(uintptr_t)g_cur_addr;
          const volatile uint8_t *src = (const volatile uint8_t *)DMA_BUF_BASE;
          for (uint32_t i = 0; i < len; i++) dst[i] = src[i];
        }
        dsb_sy();
      }
      usb_prime(TX0, td_in, 0, DMA_BUF_BASE);
    }
    if ((comp & TX0) && g_need_status_out) {
      g_need_status_out = 0;
      usb_prime(RX0, td_out, 0, DMA_BUF_BASE);
    }
    if ((comp & TX0) && g_action_pending) {
      int action = g_action_pending;
      g_action_pending = 0;
      /* dTD status bits [7:0] are clear after a successful status stage. */
      if ((td_in->Info & 0xFFU) == 0U)
        return action;
    }
  }

  setup_stat = mmio_read(USB_BASE + SETUPSTAT);
  if (setup_stat & 1U) {
    USB_SETUP s;
    g_action_pending = 0;
    uint32_t retries = 1024;
    do {
      if (!--retries) return 0;
      mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) | CMD_TRIPWIRE);
      copy_mem(&s, qh[0].Setup, 8U);
    } while ((mmio_read(USB_BASE + USBCMD) & CMD_TRIPWIRE) == 0U);
    mmio_write(USB_BASE + SETUPSTAT, 1U);
    mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) & ~CMD_TRIPWIRE);
    handle_setup(mbox, &s);
  }
  return 0;
}

static uint32_t spmi_find_pon_channel(void) {
  if (mmio_read(SPMI_BASE + 0xF000U) < PMIC_ARB_V2)
    return PON_CHANNEL_MISSING;
  for (uint32_t i = 0U; i < 256U; i++) {
    uint32_t entry = mmio_read(SPMI_BASE + 0xF800U + i * 4U);
    if ((entry & 0xFFF00U) == 0x00800U)
      return i;
  }
  return PON_CHANNEL_MISSING;
}

static int spmi_pon_transfer(uint32_t ch, uint32_t reg, uint8_t *value, int write) {
  if (ch == PON_CHANNEL_MISSING)
    return 0;
  uint32_t base = SPMI_BASE + (write ? 0x400000U : 0xC00000U) + ch * 0x8000U;
  uint32_t opcode = write ? 0U : 1U; /* EXT_REG_WRITE/READ_LONG */
  if (write)
    mmio_write(base + 0x10U, *value);
  mmio_write(base + 0x4U, 0U);
  mmio_write(base, (opcode << 27) | (0x08U << 12) | (reg << 4));
  for (uint32_t t = 0U; t < 4096U; t++) {
    uint32_t status = mmio_read(base + 0x8U);
    if (status == 0U)
      continue;
    if (status != 1U)
      return 0;
    if (!write)
      *value = (uint8_t)mmio_read(base + 0x18U);
    return 1;
  }
  return 0;
}

static int pon_write_verified(uint32_t ch, uint32_t reg, uint8_t value) {
  uint8_t readback;
  return spmi_pon_transfer(ch, reg, &value, 1) &&
         spmi_pon_transfer(ch, reg, &readback, 0) && readback == value;
}

static void recovery_reset_delay(uint32_t counter_hz) {
  uint32_t start, now, ignored;
  __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(start), "=r"(ignored));
  do {
    __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(now), "=r"(ignored));
  } while (now - start < counter_hz / 2000U);
}

static void reboot_recovery(uint32_t ch, uint32_t counter_hz) {
  uint8_t type, enable, reason;
  uint32_t stage = 1U;
  uint32_t restored = 0U;
  if (!spmi_pon_transfer(ch, PON_PS_HOLD_TYPE, &type, 0) ||
      !spmi_pon_transfer(ch, PON_PS_HOLD_ENABLE, &enable, 0) ||
      !spmi_pon_transfer(ch, PON_RESTART_REASON, &reason, 0))
    goto failed;

  /* Match the stock kernel's PS_HOLD sequence and persistent recovery reason. */
  stage = 2U;
  if (!pon_write_verified(ch, PON_PS_HOLD_ENABLE, enable & ~PON_RESET_ENABLE))
    goto restore_enable;
  recovery_reset_delay(counter_hz);
  stage = 3U;
  if (!pon_write_verified(ch, PON_PS_HOLD_TYPE, (type & ~0xFU) | PON_HARD_RESET))
    goto restore_type;
  stage = 4U;
  if (!pon_write_verified(ch, PON_RESTART_REASON, (reason & 3U) | PON_RECOVERY))
    goto restore_reason;
  stage = 5U;
  if (!pon_write_verified(ch, PON_PS_HOLD_ENABLE, enable | PON_RESET_ENABLE))
    goto restore_reason;

  uint32_t old_imem = mmio_read(IMEM_RESTART_REASON);
  mmio_write(IMEM_RESTART_REASON, IMEM_RECOVERY);
  dsb_sy();
  stage = 6U;
  if (mmio_read(IMEM_RESTART_REASON) == IMEM_RECOVERY) {
    log_event(0x52564352U /* "RCVR" */, 0, ch, 0, 0);
    mmio_write(PS_HOLD, 0);
    dsb_sy();
    /* A successful reset takes the CPU offline. */
    stage = 7U;
    for (uint32_t i = 0U; i < 200U; i++)
      recovery_reset_delay(counter_hz);
  }
  mmio_write(IMEM_RESTART_REASON, old_imem);
restore_reason:
  if (pon_write_verified(ch, PON_RESTART_REASON, reason))
    restored |= 1U;
restore_type:
  if (pon_write_verified(ch, PON_PS_HOLD_ENABLE, enable & ~PON_RESET_ENABLE)) {
    recovery_reset_delay(counter_hz);
    if (pon_write_verified(ch, PON_PS_HOLD_TYPE, type))
      restored |= 2U;
  }
restore_enable:
  if (pon_write_verified(ch, PON_PS_HOLD_ENABLE, enable))
    restored |= 4U;
failed:
  log_event(0x52564352U /* "RCVR" */, stage, ch, restored, 0);
}

static void buttons_poll(uint32_t spmi_ch, uint8_t *prev_mask, uint8_t *seq) {
  static const uint8_t vks[3] = { 0x26U /* VK_UP */, 0x28U /* VK_DOWN */, 0x0DU /* VK_RETURN */ };
  uint8_t cur = 0U;
  if ((mmio_read(TLMM_BASE + GPIO_VOL_UP * 0x1000U + 4U) & 1U) == 0U)
    cur |= 1U;
  uint8_t pon_status;
  if (spmi_pon_transfer(spmi_ch, 0x10U, &pon_status, 0)) {
    if (pon_status & 2U)
      cur |= J250F_BUTTON_DOWN;
    if (pon_status & 1U)
      cur |= J250F_BUTTON_POWER;
  } else {
    cur |= *prev_mask & (J250F_BUTTON_DOWN | J250F_BUTTON_POWER);
  }
  if ((mmio_read(TLMM_BASE + GPIO_HOME * 0x1000U + 4U) & 1U) == 0U)
    cur |= 4U;

  mmio_write(J250F_BUTTON_ADDRESS, J250F_BUTTON_VALID | cur);
  uint8_t pressed = cur & (uint8_t)(~(*prev_mask));
  *prev_mask = cur;
  for (uint32_t i = 0U; i < 3U; i++) {
    if (pressed & (1U << i)) {
      uint8_t s = (uint8_t)(*seq + 1U);
      if (s == 0U)
        s = 1U;
      *seq = s;
      mmio_write(INPUT_MAILBOX_ADDR, ((uint32_t)s << 24) | (1U << 22) | (uint32_t)vks[i]);
      dsb_sy();
    }
  }
}

void cpu1_main(volatile CPU1_MAILBOX *mbox) {
  uint32_t v;
  /* J250fRuntimeBreadcrumb: DXE latched Home in bit 5. Wait for a PC
   * address so an unplugged boot cannot exhaust the Windows watchdog. */
  uint32_t auto_usb = !(mmio_read(BOOT_FLAGS) & HOME_DEBUG);
  uint8_t usb_started = 0;
  uint32_t usb_attempts = 0, usb_attempt_tick = 0;
  uint32_t released_at = 0, last_usb_sample = 0;
  uint32_t last_wdt_en = 0xFFFFFFFFU;
  uint32_t last_wdt_sts = 0xFFFFFFFFU;
  uint32_t last_kbug = 0xFFFFFFFFU;
  uint32_t last_kcpus = 0xFFFFFFFFU;
  uint32_t last_kticks = 0xFFFFFFFFU;
  uint32_t last_kproc = 0xFFFFFFFFU;
  uint32_t row_ticks;
  uint32_t counter_hz;
  uint32_t btn_ticks;
  uint32_t last_row_tick = 0;
  uint32_t last_btn_tick = 0;
  uint32_t last_battery_tick = 0;
  uint32_t peripherals_ready = 0;
  uint32_t resetting = 0;
  volatile struct cpu_freq *freq = (volatile struct cpu_freq *)J250F_FREQ_REPORT;
  uint32_t freq_tick = 0, freq_armed = 0;
  zero_mem((void *)freq, sizeof(*freq));
  uint32_t last_sdcc_tick = 0;
  uint32_t display_row = 0;
  uint32_t spmi_ch;
  uint8_t btn_prev = 0;
  uint8_t btn_seq = 0;
  mmio_write(J250F_BUTTON_ADDRESS, 0U);
  mmio_write(USB_OWNER, USB_MONITOR);
  mmio_write(USB_WATCH, 0);
  mmio_write(USB_OWNER + 24U, 0);
  mmio_write(0xD8007008U, 0U);
  mmio_write(0xD800700CU, 0xFFFFFFFFU);
  mmio_write(0xD8007010U, 0U);
  mmio_write(0xD8007014U, 0U);

  mbox->Magic = CPU1_MAILBOX_MAGIC;
  mbox->Version = 4;
  mbox->State = 1;

  __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(v));
  mbox->Mpidr = v;
  __asm__ volatile("mrs %0, cpsr" : "=r"(v));
  mbox->Cpsr = v;
  __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
  mbox->Sctlr = v;
  __asm__ volatile("mrc p15, 0, %0, c14, c0, 0" : "=r"(v));
  counter_hz = v;
  row_ticks = v / (5U * J250F_SHADOW_HEIGHT);
  btn_ticks = v / 50U;
  spmi_ch = spmi_find_pon_channel();

  log_event(0x54494E49U /* "INIT" */, mbox->Mpidr, mbox->Cpsr, mbox->Sctlr, mmio_read(WDT0_EN));

  for (;;) {
    uint32_t lo, hi;
    uint32_t wdt_en, wdt_sts, kbase;
    /* Runs even when the USB monitor was not selected or has no cable. */
    J250DisplayMonitorService((volatile void *)(uintptr_t)J250_DISPLAY_HANDOFF_ADDRESS, dsb_sy);
    mbox->Heartbeat++;
    __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(lo), "=r"(hi));
    mbox->CntpctLo = lo;
    mbox->CntpctHi = hi;
    /* Independent of the optional kernel-symbol monitor. Only start after
       Windows publishes the direct framebuffer and the power votes are up. */
    if (counter_hz == 19200000U && lo - freq_tick >= 1920000U) {
      uint32_t elapsed = lo - freq_tick;
      freq_tick = lo;
      /* The kernel can land outside the diagnostic scanner's range.
         Either Windows display handoff is sufficient for board I/O. */
      uint32_t frame = mmio_read(J250F_FRAME_MARKER_ADDRESS);
      if (frame == J250F_FRAME_DIRECT_MAGIC || frame == J250F_FRAME_MARKER_MAGIC)
        peripherals_ready = 1;
      if (freq_armed >= 450U) /* allow 45 seconds for Windows startup */
        cpu1_scale(freq, elapsed);
      else if (freq->enable == J250F_FREQ_ENABLE &&
               frame == J250F_FRAME_DIRECT_MAGIC)
        ++freq_armed;
      else
        freq_armed = 0;
    }
    wdt_en = mmio_read(WDT0_EN);
    wdt_sts = mmio_read(WDT0_STS);
    mbox->WdtEn = wdt_en;
    mbox->WdtSts = wdt_sts;
    if (wdt_en != last_wdt_en || wdt_sts != last_wdt_sts) {
      last_wdt_en = wdt_en;
      last_wdt_sts = wdt_sts;
      log_event(0x43544457U /* "WDTC" */, wdt_en, wdt_sts, mmio_read(WDT0_BARK), mmio_read(WDT0_BITE));
    }
    kbase = mbox->KernelBase;
    uint32_t phone_kernel = kbase & 1U;
    kbase &= ~1U;
    if (kbase != 0U) {
      trace_sdcc(lo, counter_hz, 0);
      if (mmio_read(J250F_SDCC_POWER_ARM) != 0U)
        cpu1_trace_sdcc_commands(lo, counter_hz);
      if (lo - last_sdcc_tick >= counter_hz / 25000U &&
          mmio_read(J250F_SDCC_POWER_ARM) == 1U) {
        last_sdcc_tick = lo;
        if (!(mmio_read(0x0184201CU) & (1U << 31)) &&
            (mmio_read(0x078240DCU) & 0xFU)) {
          trace_sdcc(lo, counter_hz, 1);
          int result = cpu1_service_sdcc_power(counter_hz);
          uint32_t after, ignored;
          __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(after), "=r"(ignored));
          trace_sdcc(after, counter_hz, 1);
          if (result != 0) {
            log_event(0x45504453U /* "SDPE" */, (uint32_t)result, 0, 0, 0);
            if (result == -2)
              mmio_write(J250F_SDCC_POWER_ARM, 2U);
          }
        }
      }
      uint32_t kbug = mmio_read(kbase + (phone_kernel ? 0x001CCA20U : WIN81_BUGCHECK_RVA));
      uint32_t kcpus = (uint32_t)*(volatile uint8_t *)(uintptr_t)(kbase + (phone_kernel ? 0x002270EFU : WIN81_KE_NUMBER_PROCESSORS_RVA));
      uint32_t kticks = mmio_read(kbase + (phone_kernel ? 0x00226B80U : WIN81_KE_TICK_COUNT_RVA));
      uint32_t kproc = mmio_read(kbase + (phone_kernel ? 0x00227F1CU : WIN81_PS_INITIAL_PROCESS_RVA));
      if (kbug != last_kbug || kcpus != last_kcpus || kticks != last_kticks || kproc != last_kproc) {
        last_kbug = kbug;
        last_kcpus = kcpus;
        last_kticks = kticks;
        last_kproc = kproc;
        log_event(0x434E524BU /* "KRNC" */, kbug, kcpus, kticks, kproc);
      }
    }
    if (kbase != 0U) peripherals_ready = 1;
    if (!resetting && peripherals_ready && lo - last_btn_tick >= btn_ticks) {
      last_btn_tick = lo;
      /* J250fRuntimeBreadcrumb.h: magic JRB1, flags bit 1. The runtime
         reset service needs exclusive access to the PON observer. */
      resetting = mmio_read(0xA7FFF000U) == 0x3142524AU &&
                  (mmio_read(0xA7FFF004U) & 2U);
      if (!resetting) buttons_poll(spmi_ch, &btn_prev, &btn_seq);
    }
    if ((peripherals_ready || mmio_read(0xD8007014U) == 0x42545459U) && (last_battery_tick == 0U || lo - last_battery_tick >= counter_hz)) {
      last_battery_tick = lo;
      cpu1_sample_battery(counter_hz);
    }
    dsb_sy();

    if (!usb_started) {
      if (mbox->UsbHandoff != 0U && usb_attempts < 3U &&
          (!usb_attempts || lo - usb_attempt_tick >= counter_hz)) {
        usb_attempt_tick = lo;
        ++usb_attempts;
        usb_started = usb_init(mbox);
        if (usb_started) usb_attempts = 0;
      } else if (mmio_read(J250F_SDCC_POWER_ARM) != 1U) {
        for (volatile uint32_t d = 0x10000U; d > 0U; d--) {}
      }
    } else {
      int action = usb_started == 1U ? usb_poll(mbox) : 0;
      if (action == REQUEST_RECOVERY)
        reboot_recovery(spmi_ch, counter_hz);
      if (usb_started == 1U && !resetting && usb_should_release(action, auto_usb)) {
        /* A failed attempt must stay in the monitor after watchdog recovery. */
        auto_usb = 0;
        /* Status stage is complete. Stop DMA before publishing ownership.
         * After release only sample non-destructive registers until BCK1. */
        mmio_write(USB_BASE + USBINTR, 0);
        mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) & ~CMD_RUN);
        mmio_write(USB_BASE + EPFLUSH, 0xFFFFFFFFU);
        uint32_t n = 200000U;
        while (mmio_read(USB_BASE + EPFLUSH) && --n) {}
        if (!n || (mmio_read(USB_BASE + USBCMD) & CMD_RUN)) {
          usb_started = usb_init(mbox);
        } else {
          mmio_write(USB_BASE + DEVICEADDR, 0);
          released_at = last_usb_sample = lo;
          mmio_write(USB_WATCH, USB_WAITING);
          usb_started = 2U;
          mbox->UsbHandoff = 0U;
          dsb_sy();
          /* A manual handoff also retires the USB-only reset breakpoint. */
          if (action == REQUEST_WINDOWS)
            mmio_write(BOOT_FLAGS, mmio_read(BOOT_FLAGS) & ~HOME_DEBUG);
          dsb_sy();
          mmio_write(USB_OWNER, USB_RELEASED);
          dsb_sy();
        }
      } else if (usb_started == 2U && lo - last_usb_sample >= counter_hz / 100U) {
        last_usb_sample = lo;
        uint32_t addr = mmio_read(USB_BASE + DEVICEADDR);
        uint32_t state = usb_watch_state(lo - released_at, counter_hz, addr);
        if (state != USB_WAITING) {
          mmio_write(USB_OWNER + 8U, mmio_read(USB_BASE + USBCMD));
          mmio_write(USB_OWNER + 12U, mmio_read(USB_BASE + USBSTS));
          mmio_write(USB_OWNER + 16U, mmio_read(USB_BASE + PORTSC));
          mmio_write(USB_OWNER + 20U, addr);
          /* Read-only attach diagnostics, captured before UOFF or reinit. */
          mmio_write(USB_OWNER + 28U, mmio_read(USB_BASE + 0x1A4U));
          mmio_write(USB_OWNER + 32U, mmio_read(USB_BASE + GENCONFIG2));
          mmio_write(USB_OWNER + 36U, mmio_read(USB_BASE + USBINTR));
          mmio_write(USB_OWNER + 40U, mmio_read(USB_BASE + USBMODE));
          mmio_write(USB_OWNER + 44U, mmio_read(USB_BASE + ENDPOINTLIST));
          dsb_sy();
          mmio_write(USB_WATCH, state);
          usb_started = state == USB_LIVE ? 3U : 4U;
        }
      } else if (usb_started == 4U && mmio_read(USB_OWNER) == USB_RETURNED) {
        dsb_sy();
        /* UOFF may leave RUN asserted on a failed enumeration. Once
         * Windows has granted ownership, give the hub a real detach
         * interval before presenting the monitor's different descriptors. */
        if (!((mmio_read(0x01841004U) | mmio_read(0x01841008U)) & (1U << 31))) {
          mmio_write(USB_BASE + USBINTR, 0);
          mmio_write(USB_BASE + USBCMD, mmio_read(USB_BASE + USBCMD) & ~CMD_RUN);
          dsb_sy();
        }
        last_usb_sample = lo;
        usb_started = 5U;
      } else if (usb_started == 5U && lo - last_usb_sample >= counter_hz / 4U &&
                 mmio_read(USB_OWNER) == USB_RETURNED) {
        usb_started = usb_init(mbox);
        mbox->UsbHandoff = 1U;
        mmio_write(USB_OWNER + 24U, mmio_read(USB_OWNER + 24U) + 1U);
        dsb_sy();
        mmio_write(USB_OWNER, USB_ARMED);
      }
      /* Spread a frame across USB polls. The GOP marker is published at
         ExitBootServices only for the Windows shadow-to-panel path. */
      if (J250DisplayMonitorMayDraw((const volatile void *)(uintptr_t)J250_DISPLAY_HANDOFF_ADDRESS) &&
          kbase != 0U && lo - last_row_tick >= row_ticks &&
          mmio_read(J250F_FRAME_MARKER_ADDRESS) == J250F_FRAME_MARKER_MAGIC) {
        display_scanline(display_row);
        last_row_tick = lo;
        if (++display_row == J250F_SHADOW_HEIGHT)
          display_row = 0;
      }
    }
  }
}
