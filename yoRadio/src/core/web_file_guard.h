#ifndef LE_WEB_FILE_GUARD_H
#define LE_WEB_FILE_GUARD_H
#include <stddef.h>
namespace WebFileGuard {
bool acquire();
void release();
unsigned active();
unsigned rejected();
constexpr unsigned MAX_OPEN=2;
constexpr size_t MIN_INTERNAL_FREE=20000;
constexpr size_t MIN_INTERNAL_BLOCK=8192;
}
#endif
