// EmuBuddy stand-in for MAME's src/lib/util/endianness.h: only what
// necpriv.ipp uses.
#ifndef EMUBUDDY_V30_ENDIANNESS_H
#define EMUBUDDY_V30_ENDIANNESS_H

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define NATIVE_ENDIAN_VALUE_LE_BE(leval, beval) (beval)
#else
#define NATIVE_ENDIAN_VALUE_LE_BE(leval, beval) (leval)
#endif

#endif
