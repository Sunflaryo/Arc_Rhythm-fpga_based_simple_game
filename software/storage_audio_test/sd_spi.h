#ifndef SD_SPI_H
#define SD_SPI_H

#include <stdint.h>
#include "system.h"

// If Platform Designer names the component differently, edit this alias.
#ifndef SD_SPI_BASE
#  ifdef SD_CARD_SPI_BASE
#    define SD_SPI_BASE SD_CARD_SPI_BASE
#  elif defined(SD_SPI_AVL_0_BASE)
#    define SD_SPI_BASE SD_SPI_AVL_0_BASE
#  elif defined(SD_SPI_AVL_BASE)
#    define SD_SPI_BASE SD_SPI_AVL_BASE
#  endif
#endif

#ifndef SD_SPI_BASE
#  error "SD_SPI_BASE is not defined. Name the Platform Designer SD SPI component sd_spi, or edit sd_spi.h to alias the generated *_BASE macro."
#endif

#define SD_SPI_REG_DATA     0x00
#define SD_SPI_REG_CONTROL  0x04
#define SD_SPI_REG_STATUS   0x08
#define SD_SPI_REG_DIVIDER  0x0C
#define SD_SPI_REG_VERSION  0x10

#define SD_SPI_STATUS_BUSY  (1u << 0)
#define SD_SPI_STATUS_DONE  (1u << 1)
#define SD_SPI_STATUS_CS_N  (1u << 2)
#define SD_SPI_STATUS_WP_N  (1u << 3)

#ifdef __cplusplus
extern "C" {
#endif

void     sd_spi_set_divider(uint16_t div);
void     sd_spi_set_cs(int cs_n);
uint8_t  sd_spi_transfer(uint8_t tx);
uint32_t sd_spi_reg_read(uint32_t offset);
void     sd_spi_reg_write(uint32_t offset, uint32_t value);

int      sd_card_init(void);
int      sd_card_is_sdhc(void);
int      sd_read_block(uint32_t lba, uint8_t *dst512);
const char *sd_last_error(void);

#ifdef __cplusplus
}
#endif

#endif
