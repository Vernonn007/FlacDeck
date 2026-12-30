/* Single translation unit holding the header-only library implementations. */
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_OGG
/* Keep the CRC checks: dr_flac's fast (binary search) seeking needs them. Without
 * them a seek decodes everything from the start of the file. */
#include "dr_flac.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"
