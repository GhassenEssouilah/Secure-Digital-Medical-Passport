#ifndef SECRETS_EXAMPLE_H
#define SECRETS_EXAMPLE_H

/*
 * Copy this file to Core/Inc/secrets.h (ignored by Git) and set your
 * 16-byte AES-128 pre-shared key matching the backend AES_KEY env var.
 * IMPORTANT: Must be exactly 16 ASCII characters (without counting NUL).
 */
#define SP_AES_KEY_LITERAL "CHANGE_ME_16BYTE"

#endif /* SECRETS_EXAMPLE_H */
