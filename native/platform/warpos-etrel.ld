/* The layout of the WarpOS link for the OpenRA native engine: a relocatable
 * ELF (ld -r) for tools/elf2warpos (C, host-built) to turn into a WarpOS hunk exe.
 * Every section at 0, _start at the start of .text (startupwos.o is linked
 * first; the loader jumps to the first code hunk).
 *
 * Adapted from civctp2 ctp2_code/os/amiga/warpos/warpos-etrel.ld (same
 * toolchain, MOS2WOS). Built without exceptions (plan §4): unwind and
 * exception tables go, as do the notes the converter cannot place. end.o's
 * dtor section must come last (it carries the terminating entry); our build
 * has no amiga_malloc.o special case, so only end.o is excluded from the
 * wildcard order.
 */
ENTRY(_start)

SECTIONS
{
  .text 0 : { _start = .; *(.text .text.* .gnu.linkonce.t.*) }
  .init 0 : { *(.init .init.*) }
  .fini 0 : { *(.fini .fini.*) }
  .rodata 0 : { *(.rodata .rodata.* .gnu.linkonce.r.*) }
  .ctors 0 : { __ctrslist = .; *(.ctors .ctors.*) }
  .dtors 0 : { __dtrslist = .;
               *(EXCLUDE_FILE(*end.o) .dtors EXCLUDE_FILE(*end.o) .dtors.*)
               *end.o(.dtors .dtors.*) }
  .data 0 : { *(.data .data.* .gnu.linkonce.d.*) }
  .sdata 0 : { *(.sdata .sdata.* .gnu.linkonce.s.*) }
  .sbss 0 (NOLOAD) : { *(.sbss .sbss.* .gnu.linkonce.sb.*) *(.scommon) }
  .bss 0 (NOLOAD) : { *(.bss .bss.* .gnu.linkonce.b.*) *(COMMON) }
  /DISCARD/ : {
    *(.eh_frame .eh_frame.*)
    *(.gcc_except_table .gcc_except_table.*)
    *(.comment .comment.*)
    *(.gnu.attributes)
    *(.note.GNU-stack)
  }
}
