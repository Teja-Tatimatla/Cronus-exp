MEMORY {
  FLASH     (rx)  : ORIGIN = 0x60000000, LENGTH = 1984k
  ITCM      (rwx) : ORIGIN = 0x00000000, LENGTH = 256k
  DTCM      (rwx) : ORIGIN = 0x20000000, LENGTH = 256k
  OCRAM2    (rwx) : ORIGIN = 0x20200000, LENGTH = 512k
}

ENTRY(Reset_Trampoline)

SECTIONS {
  .image : {
    KEEP(*(.flash_config))
    . = ORIGIN(FLASH) + 0x1000;
    KEEP(*(.ivt))
    KEEP(*(.boot_data))
  } > FLASH

  .bootcode : {
    . = ALIGN(4);
    KEEP(*(.bootcode))
    . = ALIGN(4);
  } > FLASH

  .isr_vector : {
    . = ALIGN(1024);
    _svector = .;
    KEEP(*(.isr_vector))
    . = ALIGN(4);
    _evector = .;
  } > ITCM AT > FLASH
  _sivector = LOADADDR(.isr_vector);

  .itcm : {
    . = ALIGN(4);
    _sitcm = .;
    *(.itcm.text*)
    . = ALIGN(4);
    _eitcm = .;
  } > ITCM AT > FLASH
  _siitcm = LOADADDR(.itcm);

  .text : {
    . = ALIGN(4);
    _stext = .;
    *(.text*)

    . = ALIGN(4);
    __device_pre_start = .;
    KEEP(*(SORT_BY_NAME(.device_init.0_*)))
    __device_pre_end = .;

    . = ALIGN(4);
    __device_post_start = .;
    KEEP(*(SORT_BY_NAME(.device_init.1_*)))
    __device_post_end = .;

    *(.rodata*)
    . = ALIGN(4);
    _etext = .;
  } > FLASH

  .data : {
    . = ALIGN(4);
    _sdata = .;
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } > DTCM AT > FLASH
  _sidata = LOADADDR(.data);

  .bss : {
    . = ALIGN(4);
    _sbss = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
  } > DTCM

  .ocram_dma(NOLOAD) : ALIGN(32) {
    __ocram_dma_start = .;
    *(.ocram_dma*)
    . = ALIGN(4);
    __ocram_dma_end = .;
  } > OCRAM2

  .ocram_trace(NOLOAD) : ALIGN(32) {
    *(.ocram_trace*)
  } > OCRAM2

  _estack = ORIGIN(DTCM) + LENGTH(DTCM);

  _flash_image_len = LOADADDR(.data) + SIZEOF(.data) - ORIGIN(FLASH);
}
