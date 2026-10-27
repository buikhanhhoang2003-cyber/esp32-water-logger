#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Modbus address convention for one RS485 bus (a DDSU666 can only be given 1-99 from its
 * button, and the manual allows 32 devices per bus):
 *   1       never assigned: new meters leave the factory with it
 *   2-10    main / common-area meters
 *   11-49   electric meter of position n: 10 + n
 *   51-89   water meter of position n:    50 + n
 *   50, 90-99 reserved
 * A position is a room slot on this logger's bus; the server maps it to a real room. */
#define METER_MAX_ROOMS 16
#define METER_MAX_POSITION 39
#define METER_NEW_ADDRESS 1
#define METER_ELECTRIC_BASE 10
#define METER_WATER_BASE 50
#define METER_MAX_ADDRESS 99

typedef struct {
    uint8_t position;
    uint8_t electric_slave;
    uint8_t water_slave;
} room_address_t;

typedef enum {
    METER_ROLE_INVALID,
    METER_ROLE_NEW,       /* 1 */
    METER_ROLE_MAIN,      /* 2-10 */
    METER_ROLE_ELECTRIC,
    METER_ROLE_WATER,
    METER_ROLE_RESERVED,  /* 50, 90-99 */
} meter_role_t;

/* Parses positions such as "1-12" or "1,2,5" or "1-4,7"; positions 1-39, no repeats, at most
 * `capacity`. Fills rooms in ascending position order with the addresses of the convention. */
bool meter_parse_positions(const char *text, room_address_t rooms[], size_t capacity, size_t *count);

/* What the convention reserves `address` for; *position is set for electric and water addresses. */
meter_role_t meter_address_role(unsigned address, unsigned *position);

/* Index of the only room whose `missing` flag is set: -1 when none is, -2 when several are. */
int meter_only_missing(const bool missing[], size_t count);
