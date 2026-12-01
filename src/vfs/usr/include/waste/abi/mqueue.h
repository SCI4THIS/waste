#ifndef WASTE_ABI_MQUEUE_H
#define WASTE_ABI_MQUEUE_H

#define WASTE_MQ_OPEN 1u
#define WASTE_MQ_CLOSE 2u
#define WASTE_MQ_UNLINK 3u
#define WASTE_MQ_GETATTR 4u
#define WASTE_MQ_SETATTR 5u
#define WASTE_MQ_SEND 6u
#define WASTE_MQ_RECEIVE 7u
#define WASTE_MQ_MAX 64u
#define WASTE_MQ_MESSAGE_MAX 256u
#define WASTE_MQ_MSGSIZE_MAX 8192u
#define WASTE_MQ_PRIO_MAX 32768u
#define WASTE_MQ_ATTR_BYTES 32u
#define WASTE_MQ_NAME_MAX 255u

/* mqueue_v1(op, descriptor/name, buffer, size/flags, priority/mode,
 *           priority-output/old-attributes, absolute-realtime-timespec) ->
 * i32 value or negative errno. Guest mq_attr is eight little-endian i32s;
 * only its first four words are public. No host struct crosses this ABI.
 * OPEN takes the name in descriptor/name, optional attributes in buffer,
 * flags in size/flags and mode in priority/mode. GET/SETATTR take the new or
 * queried attributes in buffer and optional old attributes in argument 6.
 * SEND/RECEIVE use arguments 3/4 for data/span and optional timeout in 7.
 * A parked send owns copied bytes, and every parked operation pins its open
 * description, not merely a recyclable descriptor number.
 */
#endif
