#include "sd_spi.h"
#include "io.h"
#include <stdio.h>
#include <string.h>

static int g_sdhc = 0;
static const char *g_sd_error = "none";

static void sd_error(const char *msg) {
    g_sd_error = msg;
}

const char *sd_last_error(void) {
    return g_sd_error;
}

uint32_t sd_spi_reg_read(uint32_t offset) {
    return IORD_32DIRECT(SD_SPI_BASE, offset);
}

void sd_spi_reg_write(uint32_t offset, uint32_t value) {
    IOWR_32DIRECT(SD_SPI_BASE, offset, value);
}

void sd_spi_set_divider(uint16_t div) {
    if (div < 2u) div = 2u;
    sd_spi_reg_write(SD_SPI_REG_DIVIDER, div);
}

void sd_spi_set_cs(int cs_n) {
    sd_spi_reg_write(SD_SPI_REG_CONTROL, cs_n ? 1u : 0u);
}

uint8_t sd_spi_transfer(uint8_t tx) {
    sd_spi_reg_write(SD_SPI_REG_DATA, tx);
    while (sd_spi_reg_read(SD_SPI_REG_STATUS) & SD_SPI_STATUS_BUSY) {
        // wait
    }
    return (uint8_t)(sd_spi_reg_read(SD_SPI_REG_DATA) & 0xFFu);
}

static uint8_t sd_wait_r1(unsigned max_bytes) {
    uint8_t r = 0xFF;
    for (unsigned i = 0; i < max_bytes; i++) {
        r = sd_spi_transfer(0xFF);
        if ((r & 0x80u) == 0u) {
            return r;
        }
    }
    return 0xFF;
}

static uint8_t sd_send_cmd_packet(uint8_t cmd, uint32_t arg, uint8_t crc) {
    sd_spi_transfer(0xFF);
    sd_spi_transfer((uint8_t)(0x40u | cmd));
    sd_spi_transfer((uint8_t)(arg >> 24));
    sd_spi_transfer((uint8_t)(arg >> 16));
    sd_spi_transfer((uint8_t)(arg >> 8));
    sd_spi_transfer((uint8_t)(arg));
    sd_spi_transfer(crc);
    return sd_wait_r1(16);
}

static uint8_t sd_command(uint8_t cmd, uint32_t arg, uint8_t crc, uint8_t *extra, unsigned extra_len) {
    sd_spi_set_cs(0);
    uint8_t r = sd_send_cmd_packet(cmd, arg, crc);
    for (unsigned i = 0; i < extra_len; i++) {
        extra[i] = sd_spi_transfer(0xFF);
    }
    sd_spi_set_cs(1);
    sd_spi_transfer(0xFF);
    return r;
}

int sd_card_is_sdhc(void) {
    return g_sdhc;
}

int sd_card_init(void) {
    g_sdhc = 0;
    sd_error("init started");

    // Start slow: 50 MHz/(2*250)=100 kHz. SD cards require <=400 kHz during init.
    sd_spi_set_divider(250);
    sd_spi_set_cs(1);

    for (int i = 0; i < 16; i++) {
        sd_spi_transfer(0xFF); // at least 80 clocks with CS high
    }

    uint8_t r = 0xFF;
    for (int tries = 0; tries < 100; tries++) {
        r = sd_command(0, 0, 0x95, NULL, 0); // CMD0: GO_IDLE_STATE
        if (r == 0x01) break;
    }
    if (r != 0x01) {
        sd_error("CMD0 failed; card did not enter idle state");
        return -1;
    }

    uint8_t r7[4] = {0};
    r = sd_command(8, 0x000001AAu, 0x87, r7, 4); // CMD8: voltage/check pattern
    int v2_card = 0;
    if (r == 0x01) {
        if (r7[2] != 0x01 || r7[3] != 0xAA) {
            sd_error("CMD8 echo mismatch; card/voltage unsupported");
            return -2;
        }
        v2_card = 1;
    } else if (r & 0x04u) {
        // Illegal command: older SDSC card. The rest of the code can still read it.
        v2_card = 0;
    } else {
        sd_error("CMD8 unexpected response");
        return -3;
    }

    // ACMD41 loop: CMD55 followed by CMD41. HCS is set for SDHC-capable v2 cards.
    uint32_t acmd41_arg = v2_card ? 0x40000000u : 0u;
    for (int tries = 0; tries < 50000; tries++) {
        r = sd_command(55, 0, 0xFF, NULL, 0); // APP_CMD
        if (r > 0x01) {
            sd_error("CMD55 failed during ACMD41 loop");
            return -4;
        }
        r = sd_command(41, acmd41_arg, 0xFF, NULL, 0); // SD_SEND_OP_COND
        if (r == 0x00) break;
    }
    if (r != 0x00) {
        sd_error("ACMD41 timeout; card stayed idle");
        return -5;
    }

    if (v2_card) {
        uint8_t ocr[4] = {0};
        r = sd_command(58, 0, 0xFF, ocr, 4); // CMD58: READ_OCR
        if (r != 0x00) {
            sd_error("CMD58 failed");
            return -6;
        }
        g_sdhc = (ocr[0] & 0x40u) ? 1 : 0;
    }

    // Increase SPI clock after init. 50 MHz/(2*4)=6.25 MHz, conservative for wiring/debug.
    sd_spi_set_divider(4);
    sd_error("none");
    return 0;
}

int sd_read_block(uint32_t lba, uint8_t *dst512) {
    if (dst512 == NULL) {
        sd_error("sd_read_block NULL dst");
        return -1;
    }

    uint32_t addr = g_sdhc ? lba : (lba * 512u);

    sd_spi_set_cs(0);
    uint8_t r = sd_send_cmd_packet(17, addr, 0xFF); // CMD17: READ_SINGLE_BLOCK
    if (r != 0x00) {
        sd_spi_set_cs(1);
        sd_spi_transfer(0xFF);
        sd_error("CMD17 failed");
        return -2;
    }

    uint8_t token = 0xFF;
    for (uint32_t i = 0; i < 200000u; i++) {
        token = sd_spi_transfer(0xFF);
        if (token == 0xFEu) break;
    }
    if (token != 0xFEu) {
        sd_spi_set_cs(1);
        sd_spi_transfer(0xFF);
        sd_error("read data token timeout");
        return -3;
    }

    for (int i = 0; i < 512; i++) {
        dst512[i] = sd_spi_transfer(0xFF);
    }
    (void)sd_spi_transfer(0xFF); // CRC high
    (void)sd_spi_transfer(0xFF); // CRC low

    sd_spi_set_cs(1);
    sd_spi_transfer(0xFF);
    sd_error("none");
    return 0;
}
