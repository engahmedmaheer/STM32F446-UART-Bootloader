/*
 * bootloader.h - UART bootloader for STM32F446RE
 *
 * Author: Ahmed Maher
 *
 * Function names, command set and packet format follow Mousa Mahmoud's
 * bootloader: https://github.com/Musa-Mahmoud/Bootloader
 *
 * Packet sent by the host:
 *   [0]        number of bytes that follow this one
 *   [1]        command code
 *   [2 ...]    command data (if any)
 *   last 4     CRC
 */

#ifndef BOOTLOADER_H
#define BOOTLOADER_H

#include <stdint.h>

/*
 * Application record, stored in the last 16 bytes of flash.
 * The host writes it with BL_MEM_WRITE as the LAST step of an update.
 * The bootloader starts the application only if this record matches it.
 */
#define BL_APP_INFO_ADDR        0x0807FFF0UL
#define BL_APP_MAGIC            0x41505031UL

typedef struct
{
    uint32_t magic;     /* must be BL_APP_MAGIC */
    uint32_t size;      /* application size in bytes, multiple of 4 */
    uint32_t crc;       /* STM32 hardware CRC of the application, word by word */
} BL_AppInfo;

/* Replies to the host */
#define BL_ACK                  0xA5U   /* packet is valid */
#define BL_NACK                 0x7FU   /* packet is rejected */

/* Command codes */
#define BL_GET_VER              0x51U
#define BL_GET_HELP             0x52U
#define BL_GET_CID              0x53U
#define BL_GET_RDP_STATUS       0x54U
#define BL_GO_TO_ADDR           0x55U
#define BL_FLASH_ERASE          0x56U
#define BL_MEM_WRITE            0x57U
#define BL_EN_RW_PROTECT        0x58U
#define BL_MEM_READ             0x59U
#define BL_READ_SECTOR_STATUS   0x5AU
#define BL_OPT_READ             0x5BU   /* read OTP memory */
#define BL_DIS_WR_PROTECT       0x5CU

/* One handler per command */
void BL_voidHandleGetVerCmd(uint8_t *packet);
void BL_voidHandleGetHelpCmd(uint8_t *packet);
void BL_voidHandleGetCIDCmd(uint8_t *packet);
void BL_voidHandleGetRDPStatusCmd(uint8_t *packet);
void BL_voidHandleGoToAddressCmd(uint8_t *packet);
void BL_voidHandleFlashEraseCmd(uint8_t *packet);
void BL_voidHandleMemWriteCmd(uint8_t *packet);
void BL_voidHandleEnRWProtectCmd(uint8_t *packet);
void BL_voidHandleMemReadCmd(uint8_t *packet);
void BL_voidHandleReadSectorStatusCmd(uint8_t *packet);
void BL_voidHandleOTPReadCmd(uint8_t *packet);
void BL_voidHandleDisRWProtectCmd(uint8_t *packet);

/* Waits for host commands and runs them, never returns */
void Bootloader_UartReadData(void);

/* Starts the user application, returns only if there is no valid one */
void Bootloader_JumpToUserApp(void);

#endif /* BOOTLOADER_H */
