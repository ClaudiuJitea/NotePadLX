#ifndef _c_base_types_h_
#define _c_base_types_h_
//---------------------------------------------------------------------------
#include <stddef.h>

// NPLX: MSVC's 64-bit integer type
#ifndef __int64
#define __int64 long long
#endif

#ifdef __cplusplus
namespace c_base {
extern "C" {
#endif

typedef  int             bool_t;
typedef  unsigned char   byte_t;
typedef  unsigned short  word_t;
typedef  unsigned long   dword_t;

#ifdef __cplusplus
}
}
#endif

//---------------------------------------------------------------------------
#endif
