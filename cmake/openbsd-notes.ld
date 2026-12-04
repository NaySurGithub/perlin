/* Keep the ident note apart from 4-byte-aligned dependency metadata.
   The OpenBSD kernel skips PT_NOTE segments larger than 1024 bytes. */
OVERWRITE_SECTIONS {
    .note.openbsd.ident : ALIGN(8) {
        KEEP(*(.note.openbsd.ident))
    }
}
