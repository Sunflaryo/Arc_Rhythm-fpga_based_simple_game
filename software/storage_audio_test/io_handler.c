//io_handler.c
#include "io_handler.h"
#include <stdio.h>

#ifndef HPI_SETTLE_CYCLES
/*
 * Keep the HPI settle hook in place, but default it off to match the
 * keyboard-stable baseline timing.  If CY7C67200 HPI timing needs another
 * experiment, override this macro to 1/2/... without touching the call sites.
 */
#define HPI_SETTLE_CYCLES 0u
#endif

#if HPI_SETTLE_CYCLES > 0
static void hpi_settle(void)
{
	volatile unsigned i;
	for (i = 0; i < HPI_SETTLE_CYCLES; i++) {
		__asm__ volatile ("" ::: "memory");
	}
}
#else
/*
 * Compile out the settle hook completely when disabled.  An empty function
 * still generated calls at -O0, so this macro preserves the call-site markers
 * in source without changing the HPI waveform versus the keyboard-stable code.
 */
#define hpi_settle() do { } while (0)
#endif

void IO_init(void)
{
	*otg_hpi_reset = 1;
	*otg_hpi_cs = 1;
	*otg_hpi_r = 1;
	*otg_hpi_w = 1;
	*otg_hpi_address = 0;
	*otg_hpi_data = 0;

	// Reset OTG chip
	*otg_hpi_cs = 0;
	hpi_settle();
	*otg_hpi_reset = 0;
	hpi_settle();
	*otg_hpi_reset = 1;
	hpi_settle();
	*otg_hpi_cs = 1;
	hpi_settle();
}

void IO_write(alt_u8 Address, alt_u16 Data)
{
	// idle first
	*otg_hpi_r = 1;
	*otg_hpi_w = 1;
	*otg_hpi_cs = 1;
	hpi_settle();

	// present address/data
	*otg_hpi_address = Address;
	*otg_hpi_data = Data;
	hpi_settle();

	// write cycle: active-low CS and WR
	*otg_hpi_cs = 0;
	hpi_settle();
	*otg_hpi_w = 0;
	hpi_settle();
	*otg_hpi_w = 1;   // data latched on rising edge of nWR
	hpi_settle();
	*otg_hpi_cs = 1;
	hpi_settle();
}

alt_u16 IO_read(alt_u8 Address)
{
	alt_u16 temp;

	// idle first
	*otg_hpi_r = 1;
	*otg_hpi_w = 1;
	*otg_hpi_cs = 1;
	hpi_settle();

	// present address
	*otg_hpi_address = Address;
	hpi_settle();

	// read cycle: active-low CS and RD
	*otg_hpi_cs = 0;
	hpi_settle();
	*otg_hpi_r = 0;
	hpi_settle();
	temp = (alt_u16)(*otg_hpi_data);
	hpi_settle();
	*otg_hpi_r = 1;
	hpi_settle();
	*otg_hpi_cs = 1;
	hpi_settle();

	return temp;
}
