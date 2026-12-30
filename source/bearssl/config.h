#ifndef CONFIG_H__
#define CONFIG_H__
/* FlacDeck: plain C everywhere. Randomness and the date are handed in by
 * https.c, and the PS3's CPU has none of the special instructions. */
#define BR_64 1
#define BR_INT128 0
#define BR_UMUL128 0
#define BR_POWER8 0
#define BR_AES_X86NI 0
#define BR_SSE2 0
#define BR_RDRAND 0
#define BR_USE_GETENTROPY 0
#define BR_USE_URANDOM 0
#define BR_USE_ESP8266_RAND 0
#define BR_USE_WIN32_RAND 0
#define BR_USE_UNIX_TIME 0
#define BR_USE_WIN32_TIME 0
#define BR_LE_UNALIGNED 0
#define BR_BE_UNALIGNED 0
#endif
