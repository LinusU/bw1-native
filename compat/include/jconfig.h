/* libjpeg 6b configuration for the native build (the Windows build copies jconfig.vc).
 * boolean stays unsigned char, as the Windows configuration declares it. */
#ifndef BW1_COMPAT_JCONFIG_H
#define BW1_COMPAT_JCONFIG_H
#define HAVE_PROTOTYPES
#define HAVE_UNSIGNED_CHAR
#define HAVE_UNSIGNED_SHORT
#define HAVE_STDDEF_H
#define HAVE_STDLIB_H
#undef NEED_BSD_STRINGS
#undef NEED_SYS_TYPES_H
#undef NEED_FAR_POINTERS
#undef NEED_SHORT_EXTERNAL_NAMES
#undef INCOMPLETE_TYPES_BROKEN
#ifndef __RPCNDR_H__
typedef unsigned char boolean;
#endif
#define HAVE_BOOLEAN
#endif /* BW1_COMPAT_JCONFIG_H */
