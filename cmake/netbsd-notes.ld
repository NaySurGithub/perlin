/* Keep the native identification note in a small PT_NOTE segment.
   NetBSD's ELF exec probe skips note segments larger than 1024 bytes. */
SECTIONS {
    .note.netbsd.ident : ALIGN(8) { KEEP(*(.note.netbsd.ident)) }
}
INSERT AFTER .interp;
