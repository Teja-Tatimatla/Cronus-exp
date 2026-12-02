Snapshots from data/20261202-073359_stateregs/regs.txt

## Decoded, at the WFI point
| state | AHB source | AHB MHz | IPG MHz | CLPCR mode | core clock gated by CCM | ARM PLL | VDD_SOC V | DC_OK | GPC wake sources | SLEEPDEEP | GPT2 WAITEN |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| S0 run-WFI | PLL1 / ARM_PODF | 600.000 | 150.000 | RUN | False | 1200 MHz, locked | 1.275 | True | LPUART6, GPT2 | False | True |
| S1 idle-132 | PLL2 | 132.000 | 132.000 | WAIT | True | 1200 MHz, locked | 1.275 | True | LPUART6, GPT2 | False | True |
| S2 PLL-off | PLL2 | 132.000 | 132.000 | WAIT | True | powered down | 1.275 | True | LPUART6, GPT2 | False | True |
| S3 low-V | PLL2 | 132.000 | 132.000 | WAIT | True | powered down | 1.150 | True | LPUART6, GPT2 | False | True |

## Raw registers
| state | CCM_CACRR | CCM_CBCDR | CCM_CBCMR | CCM_CSCMR1 | CCM_CLPCR | CCM_CGPR | PLL_ARM | PLL_SYS | PLL_USB1 | DCDC_REG0 | DCDC_REG3 | GPC_IMR1 | GPC_IMR2 | GPC_IMR3 | GPC_IMR4 | GPR1 | SCB_SCR | GPT2_CR |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| S0 run-WFI | 0x00000001 | 0x000a8300 | 0xf5ae8104 | 0x67130001 | 0x0c280658 | 0x0002fe62 | 0x80002064 | 0x80002001 | 0x80003000 | 0x94030111 | 0x00000113 | 0xfdffffff | 0xffffffff | 0xffffffff | 0xffffffdf | 0x80001018 | 0x00000000 | 0x0000077b |
| S1 idle-132 | 0x00000001 | 0x000a8c00 | 0xf5a28104 | 0x67130001 | 0x0c280679 | 0x0002fe62 | 0x80002064 | 0x80002001 | 0x80003000 | 0x94030111 | 0x00000113 | 0xfdffffff | 0xffffffff | 0xffffffff | 0xffffffdf | 0x80001018 | 0x00000000 | 0x0000077b |
| S2 PLL-off | 0x00000001 | 0x000a8c00 | 0xf5a28104 | 0x67130001 | 0x0c280679 | 0x0002fe62 | 0x00001000 | 0x80002001 | 0x80003000 | 0x94030111 | 0x00000113 | 0xfdffffff | 0xffffffff | 0xffffffff | 0xffffffdf | 0x80001018 | 0x00000000 | 0x0000077b |
| S3 low-V | 0x00000001 | 0x000a8c00 | 0xf5a28104 | 0x67130001 | 0x0c280679 | 0x0002fe62 | 0x00001000 | 0x80002001 | 0x80003000 | 0x94030111 | 0x0000010e | 0xfdffffff | 0xffffffff | 0xffffffff | 0xffffffdf | 0x80001018 | 0x00000000 | 0x0000077b |
