#ifndef BUSOTA_RINGBUF_H
#define BUSOTA_RINGBUF_H
#include <stdint.h>
typedef struct {
    uint8_t *buf;
    uint16_t size;
    volatile uint16_t head;
    volatile uint16_t tail;
} ringbuf_t;
void rb_init(ringbuf_t *rb, uint8_t *storage, uint16_t size);
uint16_t rb_write(ringbuf_t *rb, const void *src, uint16_t len);
uint16_t rb_read(ringbuf_t *rb, void *dst, uint16_t len);
uint16_t rb_used(const ringbuf_t *rb);
uint16_t rb_free(const ringbuf_t *rb);
void rb_reset(ringbuf_t *rb);


#endif //BUSOTA_RINGBUF_H
