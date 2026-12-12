/* MSVC <direct.h>: directory functions. */
#ifndef BW1_COMPAT_DIRECT_H
#define BW1_COMPAT_DIRECT_H

#include "bw1_crt.h"

BW1_EXTERN_C_BEGIN

int _mkdir(const char* dirname);
int _rmdir(const char* dirname);
int _chdir(const char* dirname);
char* _getcwd(char* buffer, int maxlen);

BW1_EXTERN_C_END

#endif /* BW1_COMPAT_DIRECT_H */
