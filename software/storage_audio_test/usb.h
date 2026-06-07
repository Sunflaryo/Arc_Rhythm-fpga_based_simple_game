#ifndef USB_H_
#define USB_H_

#include "alt_types.h"

/* HPI registers */
#define HPI_DATA    0
#define HPI_MAILBOX 1
#define HPI_ADDR    2
#define HPI_STATUS  3

#define CY7C67200_0_BASE CY7C67200_IF_0_BASE

void UsbWrite(alt_u16 Address, alt_u16 Data);
alt_u16 UsbRead(alt_u16 Address);

void UsbSoftReset();

void UsbSetAddress();        // Set Address
void UsbGetDeviceDesc1();    // Get Device Descriptor -1
void UsbGetDeviceDesc2();    // Get Device Descriptor -2
void UsbGetConfigDesc1();    // Get Configuration Descriptor -1
void UsbGetConfigDesc2();    // Get Configuration Descriptor -2
void UsbSetConfig();         // Set Configuration
void UsbClassRequest();      // Class Request
void UsbGetHidDesc();        // Get HID Descriptor
void UsbGetReportDesc();     // Get Report Descriptor

alt_u16 UsbWaitTDListDone(); // Check and wait until HUSB_TDListDone is read from HPI Data
alt_u16 UsbGetRetryCnt();    // Get RetryCnt for sending the TD

void UsbPrintMem();          // Print the memory contents of EZ-OTG

#endif /* USB_H_ */
