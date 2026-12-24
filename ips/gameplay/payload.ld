ENTRY(payload_entry)
SECTIONS {
  /* Census UpdateRows has been redirected to settingsRow. */
  .flowers oldRow : { KEEP(*(.of_flowers)) *(.of_pose) }
  ASSERT(. <= oldRow + 0x4c8, "Census row code overflow")
  /* Replace the unused Census display readers. Statistics still update normally. */
  .settings census_begin : {
    KEEP(*settings*.o(.text* .rodata*))
    *native_fs.o(.text* .rodata*)
  }
  ASSERT(. <= census_end, "Census code overflow")
  /* The bootstrap unpacks the main payload here. The two sections above stay in the game image. */
  . = 0x00AFA000;
  .text : {
    KEEP(*(.text.entry)) *(.text .text.*)
    *(EXCLUDE_FILE (*native_placements.o *runtime.o *payload.o) .rodata .rodata.*)
  }
  .of_debug_api : { KEEP(*(.of_debug_api)) }
  ASSERT(. <= payload_data, "RX payload too large")
  . = payload_data;
  .data : {
    KEEP(*(.state.status)) *(.data .data.*)
    /* Store the remaining constant tables with the initialized data. */
    *(.rodata .rodata.*)
    . = ALIGN(4);
    __init_array_start = .; KEEP(*(.init_array .init_array.*)) __init_array_end = .;
  }
  .bss (NOLOAD) : { __payload_bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(4); __payload_bss_end = .; }
  ASSERT(. <= 0x00BFA000, "RW payload too large")
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.fini_array*) }
}
