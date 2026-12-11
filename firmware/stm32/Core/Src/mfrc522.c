#include "mfrc522.h"

static void CS_Low(void)
{
    HAL_GPIO_WritePin(RFID_CS_PORT, RFID_CS_PIN, GPIO_PIN_RESET);
}

static void CS_High(void)
{
    HAL_GPIO_WritePin(RFID_CS_PORT, RFID_CS_PIN, GPIO_PIN_SET);
}

static void MFRC522_WriteReg(uint8_t reg, uint8_t value)
{
    uint8_t buf[2] = { (reg << 1) & 0x7E, value };
    CS_Low();
    HAL_SPI_Transmit(RFID_SPI, buf, 2, 100);
    CS_High();
}

static uint8_t MFRC522_ReadReg(uint8_t reg)
{
    uint8_t addr = ((reg << 1) & 0x7E) | 0x80;
    uint8_t rx   = 0x00;
    uint8_t tx   = 0x00;
    CS_Low();
    HAL_SPI_TransmitReceive(RFID_SPI, &addr, &rx, 1, 100);
    HAL_SPI_TransmitReceive(RFID_SPI, &tx, &rx, 1, 100);
    CS_High();
    return rx;
}

static void MFRC522_SetBitMask(uint8_t reg, uint8_t mask)
{
    MFRC522_WriteReg(reg, MFRC522_ReadReg(reg) | mask);
}

static void MFRC522_ClearBitMask(uint8_t reg, uint8_t mask)
{
    MFRC522_WriteReg(reg, MFRC522_ReadReg(reg) & ~mask);
}

static void MFRC522_AntennaOn(void)
{
    uint8_t val = MFRC522_ReadReg(TxControlReg);
    if ((val & 0x03) != 0x03)
        MFRC522_SetBitMask(TxControlReg, 0x03);
}

static uint8_t MFRC522_ToCard(uint8_t command,
                               uint8_t *sendData, uint8_t sendLen,
                               uint8_t *backData, uint16_t *backLen)
{
    uint8_t  status  = MI_ERR;
    uint8_t  irqEn   = 0x00;
    uint8_t  waitIRq = 0x00;
    uint8_t  n;
    uint8_t  lastBits;
    uint32_t i;

    if (command == PCD_Transceive)
    {
        irqEn   = 0x77;
        waitIRq = 0x30;
    }

    MFRC522_WriteReg(ComIEnReg, irqEn | 0x80);
    MFRC522_ClearBitMask(ComIrqReg, 0x80);
    MFRC522_SetBitMask(FIFOLevelReg, 0x80);
    MFRC522_WriteReg(CommandReg, PCD_Idle);

    for (i = 0; i < sendLen; i++)
        MFRC522_WriteReg(FIFODataReg, sendData[i]);

    MFRC522_WriteReg(CommandReg, command);

    if (command == PCD_Transceive)
        MFRC522_SetBitMask(BitFramingReg, 0x80);

    i = 2000;
    do {
        n = MFRC522_ReadReg(ComIrqReg);
        i--;
    } while ((i != 0) && !(n & 0x01) && !(n & waitIRq));

    MFRC522_ClearBitMask(BitFramingReg, 0x80);

    if (i != 0)
    {
        if (!(MFRC522_ReadReg(ErrorReg) & 0x1B))
        {
            status = MI_OK;
            if (command == PCD_Transceive)
            {
                n = MFRC522_ReadReg(FIFOLevelReg);
                if (n == 0)
                {
                    *backLen = 0;
                    n = 1;
                }
                else
                {
                    lastBits = MFRC522_ReadReg(ControlReg) & 0x07;
                    if (lastBits)
                        *backLen = (uint16_t)((n - 1U) * 8U + lastBits);
                    else
                        *backLen = (uint16_t)(n * 8U);
                }

                if (n > MAX_UID_LEN) n = MAX_UID_LEN;
                for (i = 0; i < n; i++)
                    backData[i] = MFRC522_ReadReg(FIFODataReg);
            }
        }
    }
    return status;
}

static uint8_t MFRC522_CalculateCRC(uint8_t *data, uint8_t len, uint8_t *crcOut)
{
    uint8_t i;

    MFRC522_WriteReg(CommandReg, PCD_Idle);
    MFRC522_WriteReg(DivIrqReg, 0x04);      /* Clear CRC IRQ */
    MFRC522_SetBitMask(FIFOLevelReg, 0x80); /* Flush FIFO */

    for (i = 0; i < len; i++)
        MFRC522_WriteReg(FIFODataReg, data[i]);

    MFRC522_WriteReg(CommandReg, PCD_CalcCRC);

    i = 0xFF;
    do
    {
        uint8_t n = MFRC522_ReadReg(DivIrqReg);
        i--;
        if (n & 0x04)
            break;
    } while (i != 0);

    if (i == 0)
        return MI_ERR;

    crcOut[0] = MFRC522_ReadReg(CRCResultRegL);
    crcOut[1] = MFRC522_ReadReg(CRCResultRegH);
    return MI_OK;
}

static uint8_t MFRC522_SelectCascade(uint8_t selCode,
                                     uint8_t *uidPart,
                                     uint8_t *sak)
{
    uint8_t  i;
    uint8_t  buf[9];
    uint16_t backBits;
    uint8_t  bcc = 0;

    buf[0] = selCode;
    buf[1] = 0x70;
    for (i = 0; i < 5; i++)
    {
        buf[2 + i] = uidPart[i];
        bcc ^= uidPart[i];
    }

    /* Sanity: uidPart[4] must already be BCC */
    if (bcc != 0x00)
        return MI_ERR;

    if (MFRC522_CalculateCRC(buf, 7, &buf[7]) != MI_OK)
        return MI_ERR;

    if (MFRC522_ToCard(PCD_Transceive, buf, 9, buf, &backBits) != MI_OK)
        return MI_ERR;

    if (backBits != 0x18)
        return MI_ERR;

    *sak = buf[0];
    return MI_OK;
}

void MFRC522_Init(void)
{
    CS_High();
    HAL_GPIO_WritePin(RFID_RST_PORT, RFID_RST_PIN, GPIO_PIN_RESET);
    HAL_Delay(5);
    HAL_GPIO_WritePin(RFID_RST_PORT, RFID_RST_PIN, GPIO_PIN_SET);
    HAL_Delay(50);

    MFRC522_WriteReg(CommandReg,    PCD_SoftReset);
    HAL_Delay(10);

    MFRC522_WriteReg(TModeReg,      0x8D);
    MFRC522_WriteReg(TPrescalerReg, 0x3E);
    MFRC522_WriteReg(TReloadRegL,   30);
    MFRC522_WriteReg(TReloadRegH,   0);
    MFRC522_WriteReg(TxASKReg,      0x40);
    MFRC522_WriteReg(ModeReg,       0x3D);

    MFRC522_AntennaOn();
}

uint8_t MFRC522_Request(uint8_t reqMode, uint8_t *tagType)
{
    uint16_t backBits;
    uint8_t  ioBuf[MAX_UID_LEN] = {0};

    MFRC522_WriteReg(BitFramingReg, 0x07);
    ioBuf[0] = reqMode;
    if (MFRC522_ToCard(PCD_Transceive, ioBuf, 1, ioBuf, &backBits) != MI_OK)
        return MI_ERR;
    tagType[0] = ioBuf[0];
    tagType[1] = ioBuf[1];
    return (backBits == 0x10) ? MI_OK : MI_ERR;
}

uint8_t MFRC522_Anticoll(uint8_t *serNum)
{
    uint16_t len;
    uint8_t  i;
    uint8_t  check = 0;
    uint8_t  cmd[2] = { PICC_ANTICOLL, 0x20 };
    uint8_t  rxBuf[MAX_UID_LEN] = {0};

    MFRC522_WriteReg(BitFramingReg, 0x00);

    if (MFRC522_ToCard(PCD_Transceive, cmd, 2, rxBuf, &len) != MI_OK)
        return MI_ERR;

    for (i = 0; i < 4; i++)
        check ^= rxBuf[i];

    if (check != rxBuf[4])
        return MI_ERR;

    for (i = 0; i < 5; i++)
        serNum[i] = rxBuf[i];

    return MI_OK;
}

uint8_t MFRC522_IsCardPresent(void)
{
    uint8_t tag[2];
    if (MFRC522_Request(PICC_REQA, tag) == MI_OK)
        return 1;
    /* Also wake cards that are in HALT state. */
    return (MFRC522_Request(PICC_WUPA, tag) == MI_OK) ? 1 : 0;
}

uint8_t MFRC522_ReadCardUID(uint8_t *uid, uint8_t *uidLen)
{
    uint8_t  selCodes[3] = { PICC_SELECTTAG, PICC_SELECTTAG_CL2, PICC_SELECTTAG_CL3 };
    uint8_t  lvl;
    uint8_t  uidPart[5];
    uint8_t  cmd[2];
    uint8_t  sak;
    uint16_t backBits;
    uint8_t  tmpLen = 0;
    uint8_t  i;
    uint8_t  tagType[2];

    if (MFRC522_Request(PICC_REQA, tagType) != MI_OK)
    {
        if (MFRC522_Request(PICC_WUPA, tagType) != MI_OK)
            return MI_NOTAGERR;
    }

    for (lvl = 0; lvl < 3; lvl++)
    {
        cmd[0] = selCodes[lvl];
        cmd[1] = 0x20;
        MFRC522_WriteReg(BitFramingReg, 0x00);

        if (MFRC522_ToCard(PCD_Transceive, cmd, 2, uidPart, &backBits) != MI_OK)
            return MI_ERR;

        if (backBits != 0x28)
            return MI_ERR;

        if ((uidPart[0] ^ uidPart[1] ^ uidPart[2] ^ uidPart[3]) != uidPart[4])
            return MI_ERR;

        if (MFRC522_SelectCascade(selCodes[lvl], uidPart, &sak) != MI_OK)
            return MI_ERR;

        if (uidPart[0] == PICC_CT)
        {
            if ((tmpLen + 3) > MAX_UID_LEN)
                return MI_ERR;
            for (i = 1; i <= 3; i++)
                uid[tmpLen++] = uidPart[i];
        }
        else
        {
            if ((tmpLen + 4) > MAX_UID_LEN)
                return MI_ERR;
            for (i = 0; i < 4; i++)
                uid[tmpLen++] = uidPart[i];
        }

        if ((sak & 0x04) == 0)
            break;
    }

    if (tmpLen == 0)
        return MI_ERR;

    *uidLen = tmpLen;
    return MI_OK;
}

void MFRC522_Halt(void)
{
    uint8_t  buf[4];
    uint16_t backBits;
    uint8_t  backBuf[2];

    buf[0] = PICC_HALT;
    buf[1] = 0x00;
    if (MFRC522_CalculateCRC(buf, 2, &buf[2]) != MI_OK)
        return;

    (void)MFRC522_ToCard(PCD_Transceive, buf, 4, backBuf, &backBits);
}

uint8_t MFRC522_ReadVersion(void)
{
    return MFRC522_ReadReg(0x37);
}

uint8_t MFRC522_GetTxControl(void)
{
    return MFRC522_ReadReg(TxControlReg);
}
