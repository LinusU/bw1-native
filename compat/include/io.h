/* MSVC <io.h>: low-level file descriptor calls and file helpers.
 * MSVC's long is 32 bits, so long-typed results here are int32_t. */
#ifndef BW1_COMPAT_IO_H
#define BW1_COMPAT_IO_H

#include <stdint.h>
#include <stdio.h>

#include "bw1_crt.h"

#define _O_RDONLY 0x0000
#define _O_WRONLY 0x0001
#define _O_RDWR 0x0002
#define _O_APPEND 0x0008
#define _O_CREAT 0x0100
#define _O_TRUNC 0x0200
#define _O_EXCL 0x0800
#define _O_TEXT 0x4000
#define _O_BINARY 0x8000

#define _S_IREAD 0x0100
#define _S_IWRITE 0x0080

#define _SH_DENYNO 0x0040

#ifndef F_OK
#define F_OK 0
#endif
#ifndef W_OK
#define W_OK 2
#endif
#ifndef R_OK
#define R_OK 4
#endif
#ifndef X_OK
#define X_OK 1
#endif

BW1_EXTERN_C_BEGIN

int _open(const char* path, int oflag, ...);
int _close(int fd);
int _read(int fd, void* buffer, unsigned int count);
int _write(int fd, const void* buffer, unsigned int count);
int32_t _lseek(int fd, int32_t offset, int origin);
int32_t _filelength(int fd);
int _chmod(const char* path, int mode);
int _unlink(const char* path);
int _isatty(int fd);
int _setmode(int fd, int mode);
int _eof(int fd);
int _fileno(FILE* stream);
FILE* _fdopen(int fd, const char* mode);

BW1_EXTERN_C_END

#endif /* BW1_COMPAT_IO_H */
