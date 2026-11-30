#include "protocol.h"
#include <errno.h>
#include <string.h>
uint32_t wire_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
void wire_put_u32(uint8_t *p, uint32_t x) {
    p[0]=(uint8_t)x; p[1]=(uint8_t)(x>>8); p[2]=(uint8_t)(x>>16); p[3]=(uint8_t)(x>>24);
}
void protocol_encode_header(uint8_t out[12], uint32_t type, uint32_t length, uint32_t seq) {
    wire_put_u32(out,type); wire_put_u32(out+4,length); wire_put_u32(out+8,seq);
}
void protocol_rx_init(ProtocolRx *rx) { memset(rx,0,sizeof(*rx)); rx->needed=12; }
int protocol_rx_byte(ProtocolRx *rx, uint8_t byte, WireCommand *cmd) {
    if (rx->used >= sizeof(rx->bytes)) return -EPROTO;
    rx->bytes[rx->used++]=byte;
    if (rx->used==12) {
        uint32_t type=wire_u32(rx->bytes), len=wire_u32(rx->bytes+4);
        if (wire_u32(rx->bytes+8)!=0 ||
            !((type==MSG_CONFIG && len==8) || ((type==MSG_START || type==MSG_STOP) && len==0)))
            return -EPROTO;
        rx->needed=12+len;
    }
    if (rx->used != rx->needed) return 0;
    memset(cmd,0,sizeof(*cmd)); cmd->type=wire_u32(rx->bytes);
    if (cmd->type==MSG_CONFIG) {
        cmd->sample_rate_hz=wire_u32(rx->bytes+12); cmd->channel_mask=wire_u32(rx->bytes+16);
    }
    protocol_rx_init(rx); return 1;
}
int32_t protocol_error(uint32_t op, int e) {
    if (!e) return 0;
    if (e==EINVAL) return op==MSG_CONFIG ? -1 : -2;
    if (e==EBUSY) return -2;
    if (e==EOVERFLOW) return -5;
    if (e==ETIMEDOUT) return -6;
    if (e==EPROTO) return -7;
    if (e==EIO && op==MSG_STOP) return -4;
    return -3;
}
