// What the check of an update needs of mbedtls. On the board, ESP-IDF's own settings count
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_MD_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_PKCS1_V21
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY // lets a test take the memory away
#define MBEDTLS_RSA_C
#define MBEDTLS_SHA256_C
