#include <stdint.h>

#include <imxrt1062.h>
#include <board.h>
#include <cronus/pinctrl.h>

const struct pin_ctrl board_pins[] = {
  { .mux = &IOMUXC_MUX_B0_03,    .mux_val = 5, .pad = &IOMUXC_PAD_B0_03,    .pad_val = 0x10B0 },
  { .mux = &IOMUXC_MUX_AD_B1_02, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_02, .pad_val = 0x10B0,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = SCOPE_PIN_14 },
  { .mux = &IOMUXC_MUX_AD_B1_07, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_07, .pad_val = 0x10B0,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = SCOPE_PIN_16 },
  { .mux = &IOMUXC_MUX_AD_B1_06, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_06, .pad_val = 0x10B0,
    .gpr = &IOMUXC_GPR_GPR26, .gpr_mask = SCOPE_PIN_17 },

  { .mux = &IOMUXC_MUX_AD_B1_15, .mux_val = 2, .pad = &IOMUXC_PAD_AD_B1_15, .pad_val = PAD_OUT_FAST},
  { .mux = &IOMUXC_MUX_AD_B1_14, .mux_val = 2, .pad = &IOMUXC_PAD_AD_B1_14, .pad_val = PAD_OUT_FAST},
  { .mux = &IOMUXC_MUX_AD_B1_12, .mux_val = 2, .pad = &IOMUXC_PAD_AD_B1_12, .pad_val = PAD_OUT_FAST},
  { .mux = &IOMUXC_MUX_AD_B1_13, .mux_val = 2, .pad = &IOMUXC_PAD_AD_B1_13, .pad_val = PAD_IN_HYS,
    .daisy = &IOMUXC_LPSPI3_SDI_SELECT_INPUT, .daisy_val = LPSPI3_SDI_DAISY_AD_B1_13},
  { .mux = &IOMUXC_MUX_AD_B1_04, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_04, .pad_val = PAD_IN_HYS},
  { .mux = &IOMUXC_MUX_AD_B1_05, .mux_val = 5, .pad = &IOMUXC_PAD_AD_B1_05, .pad_val = PAD_IN_HYS},
};

const uint32_t board_pin_count = sizeof(board_pins) / sizeof(board_pins[0]);
