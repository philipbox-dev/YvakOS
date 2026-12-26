// Единица сборки вокруг заголовочной библиотеки. stdio ядру незачем, а аллокатор
// передаётся явно из kernel/src/ui/webp.cpp.
#define SIMPLEWEBP_DISABLE_STDIO
#define SIMPLEWEBP_IMPLEMENTATION
#include "simplewebp.h"
