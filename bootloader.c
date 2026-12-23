/*
 * bootloader.c - UART bootloader for STM32F446RE
 *
 * Author: Ahmed Maher
 *
 * Function names, command set and packet format follow Mousa Mahmoud's
 * bootloader: https://github.com/Musa-Mahmoud/Bootloader
 */

#include <string.h>

#include "main.h"
#include "bootloader.h"

/* Defined by CubeMX in main.c */
extern CRC_HandleTypeDef hcrc;
extern UART_HandleTypeDef huart2;

#define VERSION             1U

/* The bootloader uses sectors 0 and 1, the application starts at sector 2 */
#define APP_START           0x08008000UL
#define APP_MAX_SIZE        (BL_APP_INFO_ADDR - APP_START)
#define APP_FIRST_SECTOR    2U
#define SECTOR_COUNT        8U
#define ERASE_ALL           0xFFU

#define RAM_START           0x20000000UL
#define RAM_SIZE            (128UL * 1024UL)

/* OTP memory: 16 blocks of 32 bytes */
#define OTP_START           0x1FFF7800UL
#define OTP_BLOCK_COUNT     16U
#define OTP_BLOCK_SIZE      32U

/* Field positions in FLASH->OPTCR */
#define RDP_SHIFT           8U
#define NWRP_SHIFT          16U
#define NWRP_ALL            (0xFFUL << NWRP_SHIFT)

#define MODE_WRITE          1U
#define MODE_READ_WRITE     2U

#define CRC_SIZE            4U
#define STATUS_OK           0U
#define STATUS_ERROR        1U

static uint8_t u8CheckPacket(uint8_t *packet, uint32_t dataSize);
static uint8_t u8VerfiyCRC(uint8_t *data, uint32_t length, uint32_t hostCRC);
static void voidSendAck(uint8_t replyLength);
static void voidSendNack(void);
static uint8_t u8ValidateAddress(uint32_t address, uint32_t length);
static uint8_t u8ExcuteFlashErase(uint8_t firstSector, uint8_t count);
static uint8_t u8ExcuteMemWrite(uint8_t *data, uint32_t address, uint8_t length);
static uint8_t u8ExcuteEnRWProtect(uint8_t sectors, uint8_t mode);
static uint8_t u8ApplyProtection(uint32_t nwrpBits, uint32_t modeBit);
static uint8_t u8VerifyApp(void);

static void sendBytes(const void *data, uint16_t length)
{
    HAL_UART_Transmit(&huart2, (uint8_t *)data, length, HAL_MAX_DELAY);
}

/* Builds one 32-bit value from 4 bytes */
static uint32_t readU32(const uint8_t *bytes)
{
    uint32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

/* ===================== Commands ===================== */

/* 0x51: bootloader version */
void BL_voidHandleGetVerCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 0U)) { return; }

    uint8_t version = VERSION;
    voidSendAck(sizeof(version));
    sendBytes(&version, sizeof(version));
}

/* 0x52: list of supported commands */
void BL_voidHandleGetHelpCmd(uint8_t *packet)
{
    static const uint8_t commands[] = {
        BL_GET_VER,     BL_GET_HELP,      BL_GET_CID,  BL_GET_RDP_STATUS,
        BL_GO_TO_ADDR,  BL_FLASH_ERASE,   BL_MEM_WRITE, BL_EN_RW_PROTECT,
        BL_MEM_READ,    BL_READ_SECTOR_STATUS, BL_OPT_READ, BL_DIS_WR_PROTECT
    };

    if (!u8CheckPacket(packet, 0U)) { return; }

    voidSendAck(sizeof(commands));
    sendBytes(commands, sizeof(commands));
}

/* 0x53: chip ID (low 12 bits only) */
void BL_voidHandleGetCIDCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 0U)) { return; }

    uint16_t chipId = (uint16_t)(DBGMCU->IDCODE & 0x0FFFU);
    voidSendAck(sizeof(chipId));
    sendBytes(&chipId, sizeof(chipId));
}

/* 0x54: read protection level (RDP) */
void BL_voidHandleGetRDPStatusCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 0U)) { return; }

    uint8_t level = (uint8_t)(FLASH->OPTCR >> RDP_SHIFT);
    voidSendAck(sizeof(level));
    sendBytes(&level, sizeof(level));
}

/* 0x55: jump to an address and run it. Data: address (4) */
void BL_voidHandleGoToAddressCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 4U)) { return; }

    uint32_t address = readU32(&packet[2]);
    uint8_t status = u8ValidateAddress(address, 2U);

    voidSendAck(sizeof(status));
    sendBytes(&status, sizeof(status));

    if (status == STATUS_OK)
    {
        /* Bit 0 must be 1 so the CPU stays in Thumb mode */
        void (*code)(void) = (void (*)(void))(address | 1U);
        code();
    }
}

/* 0x56: erase. Data: first sector (1), count (1) */
void BL_voidHandleFlashEraseCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 2U)) { return; }

    voidSendAck(1U);

    /* The LED stays on during the erase */
    HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_SET);
    uint8_t status = u8ExcuteFlashErase(packet[2], packet[3]);
    HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);

    sendBytes(&status, sizeof(status));
}

/* 0x57: write. Data: address (4), length (1), then the bytes */
void BL_voidHandleMemWriteCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 5U)) { return; }

    uint8_t length = packet[6];
    uint8_t status = STATUS_ERROR;

    voidSendAck(sizeof(status));

    /* Must match the received size: command + address + length + CRC = 10 */
    if (packet[0] == length + 10U)
    {
        status = u8ExcuteMemWrite(&packet[7], readU32(&packet[2]), length);
    }

    sendBytes(&status, sizeof(status));
}

/* 0x58: enable protection. Data: sectors (one bit each), mode (1) */
void BL_voidHandleEnRWProtectCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 2U)) { return; }

    voidSendAck(1U);
    uint8_t status = u8ExcuteEnRWProtect(packet[2], packet[3]);
    sendBytes(&status, sizeof(status));
}

/* 0x59: read. Data: address (4), length (1). Bad address = NACK */
void BL_voidHandleMemReadCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 5U)) { return; }

    uint32_t address = readU32(&packet[2]);
    uint8_t length = packet[6];

    if (u8ValidateAddress(address, length) != STATUS_OK)
    {
        voidSendNack();
        return;
    }

    voidSendAck(length);
    sendBytes((const void *)address, length);
}

/* 0x5A: protection state. Bits 0-7 = nWRP, bit 15 = mode (SPRMOD) */
void BL_voidHandleReadSectorStatusCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 0U)) { return; }

    uint16_t state = (uint16_t)(FLASH->OPTCR >> NWRP_SHIFT);
    voidSendAck(sizeof(state));
    sendBytes(&state, sizeof(state));
}

/* 0x5B: read one OTP block (32 bytes). Data: block number 0 to 15 */
void BL_voidHandleOTPReadCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 1U)) { return; }

    if (packet[2] >= OTP_BLOCK_COUNT)
    {
        voidSendNack();
        return;
    }

    voidSendAck(OTP_BLOCK_SIZE);
    sendBytes((const void *)(OTP_START + packet[2] * OTP_BLOCK_SIZE), OTP_BLOCK_SIZE);
}

/* 0x5C: remove write protection from all sectors */
void BL_voidHandleDisRWProtectCmd(uint8_t *packet)
{
    if (!u8CheckPacket(packet, 0U)) { return; }

    uint8_t status = STATUS_ERROR;
    voidSendAck(sizeof(status));

    /* Read protection (PCROP) cannot be removed here: it needs RDP to go
       from level 1 to 0, which erases the whole flash */
    if ((FLASH->OPTCR & FLASH_OPTCR_SPRMOD) == 0U)
    {
        status = u8ApplyProtection(NWRP_ALL, 0U);
    }

    sendBytes(&status, sizeof(status));
}

/* ===================== Helpers ===================== */

/* Checks length and CRC. On error sends NACK and returns 0 */
static uint8_t u8CheckPacket(uint8_t *packet, uint32_t dataSize)
{
    uint32_t follow = packet[0];

    if (follow >= 1U + dataSize + CRC_SIZE)
    {
        /* The CRC covers everything before it, including the length byte */
        uint32_t checked = follow + 1U - CRC_SIZE;
        if (u8VerfiyCRC(packet, checked, readU32(&packet[checked])))
        {
            return 1U;
        }
    }

    voidSendNack();
    return 0U;
}

/* Returns 1 if the CRC matches. Each byte is fed as one 32-bit word */
static uint8_t u8VerfiyCRC(uint8_t *data, uint32_t length, uint32_t hostCRC)
{
    uint32_t crc = 0U;

    __HAL_CRC_DR_RESET(&hcrc);
    for (uint32_t i = 0U; i < length; i++)
    {
        uint32_t word = data[i];
        crc = HAL_CRC_Accumulate(&hcrc, &word, 1U);
    }

    return (crc == hostCRC) ? 1U : 0U;
}

static void voidSendAck(uint8_t replyLength)
{
    uint8_t reply[2] = { BL_ACK, replyLength };
    sendBytes(reply, sizeof(reply));
}

static void voidSendNack(void)
{
    uint8_t reply = BL_NACK;
    sendBytes(&reply, sizeof(reply));
}

/* The whole range must be inside flash or inside RAM */
static uint8_t u8ValidateAddress(uint32_t address, uint32_t length)
{
    uint32_t flashSize = FLASH_END - FLASH_BASE + 1U;

    if (address >= FLASH_BASE && address - FLASH_BASE <= flashSize - length)
    {
        return STATUS_OK;
    }
    if (address >= RAM_START && address - RAM_START <= RAM_SIZE - length)
    {
        return STATUS_OK;
    }
    return STATUS_ERROR;
}

static uint8_t u8ExcuteFlashErase(uint8_t firstSector, uint8_t count)
{
    /* Erase all = everything except the bootloader itself */
    if (firstSector == ERASE_ALL)
    {
        firstSector = APP_FIRST_SECTOR;
        count = SECTOR_COUNT - APP_FIRST_SECTOR;
    }

    if (firstSector < APP_FIRST_SECTOR || firstSector >= SECTOR_COUNT ||
        count == 0U || count > SECTOR_COUNT - firstSector)
    {
        return STATUS_ERROR;
    }

    FLASH_EraseInitTypeDef erase = {0};
    uint32_t failedSector = 0U;

    erase.TypeErase = FLASH_TYPEERASE_SECTORS;
    erase.Banks = FLASH_BANK_1;
    erase.Sector = firstSector;
    erase.NbSectors = count;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;

    HAL_FLASH_Unlock();
    HAL_StatusTypeDef result = HAL_FLASHEx_Erase(&erase, &failedSector);
    HAL_FLASH_Lock();

    return (result == HAL_OK) ? STATUS_OK : STATUS_ERROR;
}

static uint8_t u8ExcuteMemWrite(uint8_t *data, uint32_t address, uint8_t length)
{
    if (u8ValidateAddress(address, length) != STATUS_OK)
    {
        return STATUS_ERROR;
    }

    /* RAM: plain copy. Note that the bootloader's own variables live here */
    if (address >= RAM_START)
    {
        memcpy((void *)address, data, length);
        return STATUS_OK;
    }

    /* Never write over the bootloader */
    if (address < APP_START)
    {
        return STATUS_ERROR;
    }

    /* Flash: byte by byte, stop at the first error */
    HAL_StatusTypeDef result = HAL_OK;

    HAL_FLASH_Unlock();
    for (uint32_t i = 0U; i < length && result == HAL_OK; i++)
    {
        result = HAL_FLASH_Program(FLASH_TYPEPROGRAM_BYTE, address + i, data[i]);
    }
    HAL_FLASH_Lock();

    return (result == HAL_OK) ? STATUS_OK : STATUS_ERROR;
}

static uint8_t u8ExcuteEnRWProtect(uint8_t sectors, uint8_t mode)
{
    uint32_t bits = (uint32_t)sectors << NWRP_SHIFT;

    if (mode == MODE_WRITE && (FLASH->OPTCR & FLASH_OPTCR_SPRMOD) == 0U)
    {
        /* Write protection: 0 means protected, so the bits are inverted */
        return u8ApplyProtection(~bits & NWRP_ALL, 0U);
    }

    /* Read/write protection: 1 means protected. Not allowed on the
       bootloader sectors because it reads its own data from them.
       On application sectors it also blocks u8VerifyApp from reading them,
       so the application will not start */
    if (mode == MODE_READ_WRITE && (sectors & ((1U << APP_FIRST_SECTOR) - 1U)) == 0U)
    {
        return u8ApplyProtection(bits, FLASH_OPTCR_SPRMOD);
    }

    return STATUS_ERROR;
}

/* Writes the protection settings to the option bytes */
static uint8_t u8ApplyProtection(uint32_t nwrpBits, uint32_t modeBit)
{
    HAL_StatusTypeDef result = HAL_FLASH_OB_Unlock();

    if (result == HAL_OK)
    {
        while (__HAL_FLASH_GET_FLAG(FLASH_FLAG_BSY)) { }

        MODIFY_REG(FLASH->OPTCR, NWRP_ALL | FLASH_OPTCR_SPRMOD, nwrpBits | modeBit);
        result = HAL_FLASH_OB_Launch();
    }
    HAL_FLASH_OB_Lock();

    return (result == HAL_OK) ? STATUS_OK : STATUS_ERROR;
}

/* Returns 1 if the whole application matches its record.
   An interrupted update leaves a missing or wrong record, so it returns 0 */
static uint8_t u8VerifyApp(void)
{
    const BL_AppInfo *info = (const BL_AppInfo *)BL_APP_INFO_ADDR;

    /* Check the size first, so the CRC never reads outside the application */
    if (info->magic != BL_APP_MAGIC || info->size < 8U ||
        info->size > APP_MAX_SIZE || (info->size % 4U) != 0U)
    {
        return 0U;
    }

    /* HAL_CRC_Calculate resets the CRC unit, then reads 32-bit words */
    uint32_t crc = HAL_CRC_Calculate(&hcrc, (uint32_t *)APP_START, info->size / 4U);
    __HAL_CRC_DR_RESET(&hcrc);

    return (crc == info->crc) ? 1U : 0U;
}

/* ===================== Startup ===================== */

void Bootloader_UartReadData(void)
{
    static uint8_t packet[256];

    while (1)
    {
        /* The first byte tells how many bytes follow */
        if (HAL_UART_Receive(&huart2, packet, 1U, HAL_MAX_DELAY) != HAL_OK)
        {
            continue;
        }
        if (packet[0] == 0U ||
            HAL_UART_Receive(&huart2, &packet[1], packet[0], 1000U) != HAL_OK)
        {
            voidSendNack();
            continue;
        }

        switch (packet[1])
        {
            case BL_GET_VER:            BL_voidHandleGetVerCmd(packet);           break;
            case BL_GET_HELP:           BL_voidHandleGetHelpCmd(packet);          break;
            case BL_GET_CID:            BL_voidHandleGetCIDCmd(packet);           break;
            case BL_GET_RDP_STATUS:     BL_voidHandleGetRDPStatusCmd(packet);     break;
            case BL_GO_TO_ADDR:         BL_voidHandleGoToAddressCmd(packet);      break;
            case BL_FLASH_ERASE:        BL_voidHandleFlashEraseCmd(packet);       break;
            case BL_MEM_WRITE:          BL_voidHandleMemWriteCmd(packet);         break;
            case BL_EN_RW_PROTECT:      BL_voidHandleEnRWProtectCmd(packet);      break;
            case BL_MEM_READ:           BL_voidHandleMemReadCmd(packet);          break;
            case BL_READ_SECTOR_STATUS: BL_voidHandleReadSectorStatusCmd(packet); break;
            case BL_OPT_READ:           BL_voidHandleOTPReadCmd(packet);          break;
            case BL_DIS_WR_PROTECT:     BL_voidHandleDisRWProtectCmd(packet);     break;
            default:                    voidSendNack();                           break;
        }
    }
}

void Bootloader_JumpToUserApp(void)
{
    /* Missing, incomplete or damaged application: stay in the bootloader */
    if (!u8VerifyApp())
    {
        return;
    }

    /* First word of the application = stack address, second = entry point */
    uint32_t stackTop = *(volatile uint32_t *)APP_START;
    static void (*appReset)(void);

    /* A stack address outside RAM means no application is installed */
    if (stackTop <= RAM_START || stackTop > RAM_START + RAM_SIZE)
    {
        return;
    }
    appReset = (void (*)(void))(*(volatile uint32_t *)(APP_START + 4U));

    /* Put everything back to its reset state */
    HAL_RCC_DeInit();
    HAL_DeInit();
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL = 0U;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;

    SCB->VTOR = APP_START;
    __set_MSP(stackTop);
    appReset();
}
