#ifndef NP_IME_H
#define NP_IME_H

#include <stdbool.h>
#include <stddef.h>

/* Opens the native PS5 on-screen keyboard (SceImeDialog) to edit a UTF-8 ASCII string.
 * Returns true if the user confirmed (OK), false if cancelled or unavailable. */
bool np_ime_prompt(const char *title, const char *initial_text, char *out_buf, size_t out_cap);

#endif /* NP_IME_H */
