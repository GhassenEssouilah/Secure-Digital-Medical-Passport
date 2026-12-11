#ifndef MFRC522_H
#define MFRC522_H

#include "main.h"

#define RFID_SPI        (&hspi4)
#define RFID_CS_PORT    GPIOB
#define RFID_CS_PIN     GPIO_PIN_4
#define RFID_RST_PORT   GPIOB
#define RFID_RST_PIN    GPIO_PIN_7

#define MI_OK           0
#define MI_NOTAGERR     1
#define MI_ERR          2

#define PICC_REQA       0x26
#define PICC_WUPA       0x52
#define PICC_ANTICOLL   0x93
#define PICC_ANTICOLL_CL2 0x95
#define PICC_ANTICOLL_CL3 0x97
#define PICC_SELECTTAG  0x93
#define PICC_SELECTTAG_CL2 0x95
#define PICC_SELECTTAG_CL3 0x97
#define PICC_HALT       0x50
#define PICC_CT         0x88
#define PCD_Idle        0x00
#define PCD_MFAuthent   0x0E
#define PCD_Transceive  0x0C
#define PCD_CalcCRC     0x03
#define PCD_SoftReset   0x0F

#define CommandReg      0x01
#define ComIEnReg       0x02
#define ComIrqReg       0x04
#define DivIrqReg       0x05
#define ErrorReg        0x06
#define Status2Reg      0x08
#define FIFODataReg     0x09
#define FIFOLevelReg    0x0A
#define ControlReg      0x0C
#define BitFramingReg   0x0D
#define CollReg         0x0E
#define ModeReg         0x11
#define TxControlReg    0x14
#define TxASKReg        0x15
#define CRCResultRegH   0x21
#define CRCResultRegL   0x22
#define TModeReg        0x2A
#define TPrescalerReg   0x2B
#define TReloadRegH     0x2C
#define TReloadRegL     0x2D

#define MAX_UID_LEN     10

void    MFRC522_Init(void);
uint8_t MFRC522_Request(uint8_t reqMode, uint8_t *tagType);
uint8_t MFRC522_Anticoll(uint8_t *serNum);
uint8_t MFRC522_IsCardPresent(void);
uint8_t MFRC522_ReadCardUID(uint8_t *uid, uint8_t *uidLen);
void    MFRC522_Halt(void);
uint8_t MFRC522_ReadVersion(void);   /* ← ADD THIS */
uint8_t MFRC522_GetTxControl(void);
extern SPI_HandleTypeDef hspi4;

#endif

