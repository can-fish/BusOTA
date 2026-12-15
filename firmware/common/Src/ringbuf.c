#include "ringbuf.h"
#include <string.h>
static uint16_t mask(const ringbuf_t *r) { return (uint16_t)(r->size - 1U); }
void rb_init(ringbuf_t *r, uint8_t *s, uint16_t n) { r->buf=s; r->size=n; r->head=0U; r->tail=0U; }
uint16_t rb_used(const ringbuf_t *r) { return (uint16_t)((r->head-r->tail)&mask(r)); }
uint16_t rb_free(const ringbuf_t *r) { return (uint16_t)(r->size-1U-rb_used(r)); }
uint16_t rb_write(ringbuf_t *r,const void *src,uint16_t len) {
    const uint8_t *in=src; uint16_t n=len<rb_free(r)?len:rb_free(r), h=r->head, f;
    if (n == 0U) {
        return 0U;
    }
    f = (uint16_t)(r->size - (h & mask(r)));
    if (f > n) {
        f = n;
    }
    memcpy(&r->buf[h&mask(r)],in,f); memcpy(r->buf,&in[f],n-f); r->head=(uint16_t)((h+n)&mask(r)); return n;
}
uint16_t rb_read(ringbuf_t *r,void *dst,uint16_t len) {
    uint8_t *out=dst; uint16_t n=len<rb_used(r)?len:rb_used(r), t=r->tail, f;
    if (n == 0U) {
        return 0U;
    }
    f = (uint16_t)(r->size - (t & mask(r)));
    if (f > n) {
        f = n;
    }
    memcpy(out,&r->buf[t&mask(r)],f); memcpy(&out[f],r->buf,n-f); r->tail=(uint16_t)((t+n)&mask(r)); return n;
}
void rb_reset(ringbuf_t *r) { r->head=0U; r->tail=0U; }
