#include <stddef.h>
#include <stdint.h>

struct igx_vt;

struct igx_vt *igx_vt_create(void);
void igx_vt_destroy(struct igx_vt *vt);
int igx_vt_decode(struct igx_vt *vt, int hevc, int ten_bit, const uint8_t *const *sets, const size_t *set_sizes,
        int set_count, const uint8_t *data, size_t size, uint8_t *luma, uint8_t *chroma, size_t pitch,
        unsigned int width, unsigned int height);
