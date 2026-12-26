ENTRY(InjectStart)
SECTIONS
{
    . = 0;
    .text : { KEEP(*(.text.start)) *(.text .text.[!z]*) *(.rodata .rodata.*) KEEP(*(.text.zend)) }
    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) *(.dynamic) *(.dynsym) *(.dynstr) *(.hash) *(.gnu.hash) *(.interp) }
    ASSERT(SIZEOF(.text) > 0, "empty")
}
