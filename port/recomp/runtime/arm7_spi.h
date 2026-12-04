/* BISR: ARM7 SPI devices – touch screen (PXI channel 6), power management
 * (PXI channel 8) and microphone (PXI channel 9). See arm7_spi.c. */
#pragma once
#include <stdint.h>

/* What the PC side reports once per frame (filled by the frontend). */
typedef struct HostInput {
    int touch_down;   /* 1 = stylus on the bottom screen */
    int touch_x;      /* 0..255, bottom-screen pixels */
    int touch_y;      /* 0..191 */
    int mic_active;   /* 1 = "blow into the microphone" */
} HostInput;

/* System work area addresses used here (NitroSDK OSSystemWork at 0x027FFC00). */
#define SPI_NVRAM_OPTION_ADDR 0x027ffce4u   /* nvramUserInfo + 0x64: NVRAMConfigOption (language bits 0-2) */
#define SPI_TP_CALIB_ADDR     0x027ffcd8u   /* nvramUserInfo (0x027FFC80) + 0x58 */
#define SPI_MIC_LAST_ADDR     0x027fff90u   /* mic_last_address */
#define SPI_MIC_SAMPLE_DATA   0x027fff94u   /* mic_sampling_data */
#define SPI_TOUCH_PANEL_BUF   0x027fffaau   /* touch_panel[4] (HW_TOUCHPANEL_BUF) */

void arm7_spi_reset(void);
/* Writes the firmware touch calibration the game reads with TP_GetUserInfo. */
void arm7_spi_init_firmware(void);
/* BISR: "english", "french", "german", "italian", "spanish" or "1".."5" -> code, else -1 */
int arm7_spi_language_code(const char *name);
void arm7_spi_set_language(int code);   /* writes the firmware language the game reads */
void arm7_spi_set_input(const HostInput *in);
const HostInput *arm7_spi_input(void);

void arm7_spi_tp_command(uint32_t data);    /* channel 6 payload (word >> 6) */
void arm7_spi_mic_command(uint32_t data);   /* channel 9 payload (word >> 6) */
void arm7_spi_pm_command(uint32_t data);    /* channel 8 payload (word >> 6) */
uint8_t arm7_spi_pm_register(unsigned reg); /* PMIC register 0..4 (tests, debugging) */
/* Once per frame: touch auto-sampling messages and microphone samples. */
void arm7_spi_vblank(void);

/* Pure helpers (unit-tested) */
uint32_t arm7_spi_touch_word(const HostInput *in);   /* SPITpData: x | y<<12 | touch<<24 | validity<<25 */
uint16_t arm7_spi_raw_from_screen_x(int x);
uint16_t arm7_spi_raw_from_screen_y(int y);
int arm7_spi_tp_auto_active(void);
int arm7_spi_mic_auto_active(void);
