#ifndef PSP_RECOMP_KZL_TWINSTICK_H
#define PSP_RECOMP_KZL_TWINSTICK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void sr_kzl_twinstick_update(int active);
void sr_kzl_twinstick_reset(void);
/* Take the temporary controller profile out of a profile the game is about to save. `data` is
 * the runtime's own copy of the save, not guest memory. Returns 1 when it changed the copy. */
int sr_kzl_twinstick_clean_save(uint8_t *data, uint32_t size);

#ifdef __cplusplus
}
#endif

#endif
