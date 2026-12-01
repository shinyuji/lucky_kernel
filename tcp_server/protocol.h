#ifndef LK_PROTOCOL_H
#define LK_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
#define FRAME_BYTES (1024U * 1024U)
#define HEADER_BYTES 12U
enum { MSG_CONFIG=0x01, MSG_START=0x02, MSG_STOP=0x03,
       MSG_CONFIG_ACK=0x11, MSG_START_ACK=0x12, MSG_STOP_ACK=0x13,
       MSG_DATA=0x21, MSG_ERROR=0x31 };
typedef struct { uint32_t type, sample_rate_hz, channel_mask; } WireCommand;
typedef struct { uint8_t bytes[20]; size_t used, needed; } ProtocolRx;
uint32_t wire_u32(const uint8_t *p);
void wire_put_u32(uint8_t *p, uint32_t value);
void protocol_encode_header(uint8_t out[12], uint32_t type, uint32_t length, uint32_t seq);
void protocol_rx_init(ProtocolRx *rx);
/* 1=command completed, 0=more bytes needed, -EPROTO=invalid stream. */
int protocol_rx_byte(ProtocolRx *rx, uint8_t byte, WireCommand *cmd);
int32_t protocol_error(uint32_t operation, int error_no);
#endif
