#include "usb_keyboard.h"

#include <stdio.h>
#include <unistd.h>

#include "alt_types.h"
#include "io_handler.h"
#include "cy7c67200.h"
#include "usb.h"
#include "lcp_cmd.h"
#include "lcp_data.h"

#ifndef USB_NO_DEVICE_STRIKE_LIMIT
#define USB_NO_DEVICE_STRIKE_LIMIT 3u
#endif

#ifndef USB_TIMEOUT_EVENT_STRIKES
#define USB_TIMEOUT_EVENT_STRIKES 8u
#endif

/*
 * Transient no-device/recovery samples are useful when debugging the CY7C67200
 * line-state reads, but too noisy during normal playback.  Keep confirmed
 * removal and repeated-timeout diagnostics enabled below.
 */
#ifndef USB_VERBOSE_TRANSIENT_POLL_LOG
#define USB_VERBOSE_TRANSIENT_POLL_LOG 0
#endif

static const char *g_usb_error = "not initialized";
static alt_u16 g_ctl_reg = USB1_CTL_REG;
static alt_u16 g_no_device_mask = A_DP_STAT | A_DM_STAT;
static alt_u8  g_data_size = 8;
static alt_u8  g_toggle = 0;
static int     g_ready = 0;
static alt_u8  g_no_device_strikes = 0;
static alt_u8  g_timeout_strikes = 0;
static int     g_no_device_suspect_reported = 0;
static int     g_timeout_reported = 0;

const char *usb_keyboard_last_error(void) {
    return g_usb_error;
}

static void usb_error(const char *msg) {
    g_usb_error = msg;
}

static void usb_event_diag(const char *event, int rc, alt_u16 usb_ctl) {
    alt_u16 hpi_status = IO_read(HPI_STATUS);
    printf("[USB POLL]: %s rc=%d usb_ctl=0x%04x hpi_status=0x%04x no_dev=%u timeout=%u\n",
           event,
           rc,
           usb_ctl,
           hpi_status,
           (unsigned)g_no_device_strikes,
           (unsigned)g_timeout_strikes);
}

#if USB_VERBOSE_TRANSIENT_POLL_LOG
#define usb_transient_diag(event_, rc_, usb_ctl_) usb_event_diag((event_), (rc_), (usb_ctl_))
#else
#define usb_transient_diag(event_, rc_, usb_ctl_) do { } while (0)
#endif

static int usb_update_device_status(int rc) {
    alt_u16 usb_ctl = UsbRead(g_ctl_reg);

    if (usb_ctl & g_no_device_mask) {
        if (g_no_device_strikes != 0u) {
            usb_transient_diag("device-present recovered", rc, usb_ctl);
        }
        g_no_device_strikes = 0;
        g_no_device_suspect_reported = 0;
        return 0;
    }

    if (g_no_device_strikes < 255u) {
        g_no_device_strikes++;
    }

    if (!g_no_device_suspect_reported) {
        usb_transient_diag("suspect keyboard removed", rc, usb_ctl);
        g_no_device_suspect_reported = 1;
    }

    if (g_no_device_strikes >= USB_NO_DEVICE_STRIKE_LIMIT) {
        usb_event_diag("keyboard removed confirmed", rc, usb_ctl);
        usb_error("keyboard removed");
        g_ready = 0;
        return -3;
    }

    return 0;
}

static void usb_note_timeout(int rc) {
    if (g_timeout_strikes < 255u) {
        g_timeout_strikes++;
    }
    if (!g_timeout_reported && g_timeout_strikes >= USB_TIMEOUT_EVENT_STRIKES) {
        alt_u16 usb_ctl = UsbRead(g_ctl_reg);
        usb_event_diag("repeated transfer timeout", rc, usb_ctl);
        g_timeout_reported = 1;
    }
}

static void usb_note_transfer_ok(void) {
#if USB_VERBOSE_TRANSIENT_POLL_LOG
    if (g_timeout_reported) {
        alt_u16 usb_ctl = UsbRead(g_ctl_reg);
        usb_transient_diag("transfer timeout recovered", 0, usb_ctl);
    }
#endif
    g_timeout_strikes = 0;
    g_timeout_reported = 0;
}

static void clear_comm_regs(void) {
    for (alt_u16 addr = COMM_R0; addr <= COMM_R13; addr += 2u) {
        UsbWrite(addr, 0x0000);
    }
}

static int wait_mailbox_ack(unsigned tries) {
    while (tries-- > 0u) {
        if (IO_read(HPI_MAILBOX) == COMM_ACK) {
            return 0;
        }
        usleep(1000);
    }
    usb_error("CY7C67200 mailbox did not acknowledge command");
    return -1;
}

static int wait_sie1_message(void (*retry_fn)(void), unsigned tries) {
    while (tries-- > 0u) {
        if (IO_read(HPI_STATUS) & HPI_STATUS_SIE1msg_FLAG) {
            return 0;
        }
        if (retry_fn) {
            retry_fn();
        }
        usleep(10000);
    }
    usb_error("timeout waiting for SIE1 message");
    return -1;
}

static int wait_sie1_message_playback(void (*retry_fn)(void), unsigned tries) {
    while (tries-- > 0u) {
        if (IO_read(HPI_STATUS) & HPI_STATUS_SIE1msg_FLAG) {
            return 0;
        }
        if (retry_fn) {
            retry_fn();
        }
        usleep(1000);
    }
    usb_error("playback poll timeout waiting for SIE1 message");
    return -1;
}

static int check_td_control(const char *label) {
    alt_u16 ctl;

    UsbWaitTDListDone();
    IO_write(HPI_ADDR, 0x0508);
    ctl = IO_read(HPI_DATA);
    if (ctl != 0x0003) {
        (void)UsbGetRetryCnt();
        printf("[USB ENUM]: %s failed, TD control=0x%04x\n", label, ctl);
        usb_error(label);
        return -1;
    }
    return 0;
}

static int run_control_step(void (*start_fn)(void), const char *label) {
    start_fn();
    if (wait_sie1_message(start_fn, 200u) != 0) {
        printf("[USB ENUM]: %s timed out\n", label);
        return -1;
    }
    if (check_td_control(label) != 0) {
        return -1;
    }
    printf("[USB ENUM]: %s done\n", label);
    return 0;
}

static void write_keyboard_in_td(void) {
    IO_write(HPI_ADDR, 0x0500);
    IO_write(HPI_DATA, 0x051c);
    IO_write(HPI_DATA, 0x000f & g_data_size);
    IO_write(HPI_DATA, 0x0291);
    IO_write(HPI_DATA, (g_toggle & 1u) ? 0x0001 : 0x0041);
    IO_write(HPI_DATA, 0x0013);
    IO_write(HPI_DATA, 0x0000);
    UsbWrite(HUSB_SIE1_pCurrentTDPtr, 0x0500);
}

static void submit_keyboard_in_td(void) {
    g_toggle++;
    write_keyboard_in_td();
}

static uint8_t first_report_key(const usb_keyboard_report_t *report) {
    for (unsigned i = 0; i < USB_KEYBOARD_MAX_KEYS; i++) {
        if (report->keycodes[i] != 0u) {
            return report->keycodes[i];
        }
    }
    return 0u;
}

static void read_keyboard_report(usb_keyboard_report_t *report) {
    alt_u16 word0 = UsbRead(0x051c);
    alt_u16 word1 = UsbRead(0x051e);
    alt_u16 word2 = UsbRead(0x0520);
    alt_u16 word3 = UsbRead(0x0522);

    report->modifiers = (uint8_t)(word0 & 0x00ffu);
    report->keycodes[0] = (uint8_t)(word1 & 0x00ffu);
    report->keycodes[1] = (uint8_t)((word1 >> 8) & 0x00ffu);
    report->keycodes[2] = (uint8_t)(word2 & 0x00ffu);
    report->keycodes[3] = (uint8_t)((word2 >> 8) & 0x00ffu);
    report->keycodes[4] = (uint8_t)(word3 & 0x00ffu);
    report->keycodes[5] = (uint8_t)((word3 >> 8) & 0x00ffu);
}

int usb_keyboard_init(void) {
    alt_u16 int_stat;
    alt_u16 usb_ctl_val;
    alt_u16 fs_device = A_DP_STAT;
    alt_u8 hot_plug_count;
    alt_u16 code;

    g_ready = 0;
    g_toggle = 0;
    g_no_device_strikes = 0;
    g_timeout_strikes = 0;
    g_no_device_suspect_reported = 0;
    g_timeout_reported = 0;
    usb_error("init started");

    IO_init();
    printf("USB keyboard setup...\n");

    UsbSoftReset();
    UsbWrite(HPI_SIE1_MSG_ADR, 0);
    UsbWrite(HOST1_STAT_REG, 0xFFFF);
    UsbWrite(HUSB_pEOT, 600);

    usb_ctl_val = SOFEOP1_TO_CPU_EN | RESUME1_TO_HPI_EN;
    UsbWrite(HPI_IRQ_ROUTING_REG, usb_ctl_val);

    int_stat = A_CHG_IRQ_EN | SOF_EOP_IRQ_EN;
    UsbWrite(HOST1_IRQ_EN_REG, int_stat);

    clear_comm_regs();
    UsbWrite(COMM_INT_NUM, HUSB_SIE1_INIT_INT);
    IO_write(HPI_MAILBOX, COMM_EXEC_INT);

    while (!(IO_read(HPI_STATUS) & 0xFFFF)) {
        // wait for the Cypress BIOS to post a status word
    }
    if (wait_mailbox_ack(500000u) != 0) {
        return -1;
    }

    UsbWrite(COMM_INT_NUM, HUSB_RESET_INT);
    UsbWrite(COMM_R0, 0x003c);
    for (alt_u16 addr = COMM_R1; addr <= COMM_R13; addr += 2u) {
        UsbWrite(addr, 0x0000);
    }
    IO_write(HPI_MAILBOX, COMM_EXEC_INT);
    if (wait_mailbox_ack(500000u) != 0) {
        return -2;
    }

    g_ctl_reg = USB1_CTL_REG;
    g_no_device_mask = A_DP_STAT | A_DM_STAT;
    usb_ctl_val = UsbRead(g_ctl_reg);
    if (!(usb_ctl_val & g_no_device_mask)) {
        for (hot_plug_count = 0; hot_plug_count < 5; hot_plug_count++) {
            usleep(5000);
            usb_ctl_val = UsbRead(g_ctl_reg);
            if (usb_ctl_val & g_no_device_mask) {
                break;
            }
        }
        if (!(usb_ctl_val & g_no_device_mask)) {
            usb_error("no USB keyboard present");
            return -3;
        }
    }

    printf("[USB ENUM]: %s speed device\n", (usb_ctl_val & fs_device) ? "full" : "low");

    if (run_control_step(UsbSetAddress, "set address") != 0) return -4;
    if (run_control_step(UsbGetDeviceDesc1, "get device descriptor 1") != 0) return -5;
    if (run_control_step(UsbGetDeviceDesc2, "get device descriptor 2") != 0) return -6;
    if (run_control_step(UsbGetConfigDesc1, "get config descriptor 1") != 0) return -7;
    if (run_control_step(UsbGetConfigDesc2, "get config descriptor 2") != 0) return -8;

    IO_write(HPI_ADDR, 0x056c);
    code = IO_read(HPI_DATA) & 0x0003;
    if (code == 0x0001) {
        printf("[USB ENUM]: boot keyboard detected\n");
    } else {
        // Some USB keyboards report protocol 0 until after SET_PROTOCOL/SET_IDLE,
        // but still return a normal 8-byte interrupt report on endpoint 1.
        printf("[USB ENUM]: interface protocol code=0x%04x; continuing HID keyboard polling\n", code);
    }

    IO_write(HPI_ADDR, 0x0576);
    IO_write(HPI_DATA, 0x073F);
    IO_write(HPI_DATA, 0x8105);
    IO_write(HPI_DATA, 0x0003);
    IO_write(HPI_DATA, 0x0008);
    IO_write(HPI_DATA, 0xAC0A);
    UsbWrite(HUSB_SIE1_pCurrentTDPtr, 0x0576);

    IO_write(HPI_ADDR, 0x057c);
    g_data_size = IO_read(HPI_DATA) & 0x00ff;
    if (g_data_size == 0u) {
        g_data_size = 8u;
    }
    printf("[USB ENUM]: keyboard packet size=%u\n", (unsigned)g_data_size);

    if (run_control_step(UsbSetConfig, "set configuration") != 0) return -10;
    if (run_control_step(UsbClassRequest, "class request") != 0) return -11;
    if (run_control_step(UsbGetHidDesc, "get HID descriptor") != 0) return -12;
    if (run_control_step(UsbGetReportDesc, "get report descriptor") != 0) return -13;

    g_ready = 1;
    usb_error("none");
    return 0;
}

int usb_keyboard_poll(uint8_t *first_keycode) {
    usb_keyboard_report_t report;

    int rc = usb_keyboard_poll_report(&report);
    if (rc == 0 && first_keycode) {
        *first_keycode = first_report_key(&report);
    }
    return rc;
}

int usb_keyboard_poll_playback(uint8_t *first_keycode) {
    usb_keyboard_report_t report;

    int rc = usb_keyboard_poll_report_playback(&report);
    if (rc == 0 && first_keycode) {
        *first_keycode = first_report_key(&report);
    }
    return rc;
}

int usb_keyboard_poll_report(usb_keyboard_report_t *report) {
    usb_keyboard_report_t local_report;
    if (!report) {
        report = &local_report;
    }
    if (!g_ready) {
        usb_error("keyboard not initialized");
        return -1;
    }
    submit_keyboard_in_td();
    if (wait_sie1_message(write_keyboard_in_td, 10u) != 0) {
        usb_note_timeout(-2);
        if (usb_update_device_status(-2) == -3) {
            return -3;
        }
        return -2;
    }
    usb_note_transfer_ok();

    (void)UsbWaitTDListDone();
    read_keyboard_report(report);
    *keycode_base = (char)first_report_key(report);

    usleep(200);
    if (usb_update_device_status(0) == -3) {
        return -3;
    }

    usb_error("none");
    return 0;
}

int usb_keyboard_poll_report_playback(usb_keyboard_report_t *report) {
    usb_keyboard_report_t local_report;
    if (!report) {
        report = &local_report;
    }
    if (!g_ready) {
        usb_error("keyboard not initialized");
        return -1;
    }

    submit_keyboard_in_td();
    if (wait_sie1_message_playback(write_keyboard_in_td, 2u) != 0) {
        usb_note_timeout(-2);
        if (usb_update_device_status(-2) == -3) {
            return -3;
        }
        return -2;
    }
    usb_note_transfer_ok();

    (void)UsbWaitTDListDone();
    read_keyboard_report(report);
    *keycode_base = (char)first_report_key(report);

    if (usb_update_device_status(0) == -3) {
        return -3;
    }

    usb_error("none");
    return 0;
}
