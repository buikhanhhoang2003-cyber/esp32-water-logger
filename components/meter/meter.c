#include "meter.h"

static bool parse_position(const char **text, unsigned *position)
{
    unsigned value = 0;
    const char *cursor = *text;

    if (*cursor < '0' || *cursor > '9') {
        return false;
    }
    while (*cursor >= '0' && *cursor <= '9') {
        value = value * 10 + (unsigned)(*cursor - '0');
        if (value > METER_MAX_POSITION) {
            return false;
        }
        ++cursor;
    }
    if (value == 0) {
        return false;
    }
    *position = value;
    *text = cursor;
    return true;
}

bool meter_parse_positions(const char *text, room_address_t rooms[], size_t capacity, size_t *count)
{
    bool used[METER_MAX_POSITION + 1] = {false};
    size_t parsed = 0;

    if (count == NULL || text == NULL || rooms == NULL || capacity == 0 || *text == '\0') {
        return false;
    }
    *count = 0;
    for (;;) {
        unsigned first;
        unsigned last;

        if (!parse_position(&text, &first)) {
            return false;
        }
        last = first;
        if (*text == '-') {
            ++text;
            if (!parse_position(&text, &last) || last < first) {
                return false;
            }
        }
        for (unsigned position = first; position <= last; ++position) {
            if (used[position] || parsed == capacity) {
                return false;
            }
            used[position] = true;
            ++parsed;
        }
        if (*text == '\0') {
            break;
        }
        if (*text != ',' || text[1] == '\0') {
            return false;
        }
        ++text;
    }
    parsed = 0;
    for (unsigned position = 1; position <= METER_MAX_POSITION; ++position) {
        if (used[position]) {
            rooms[parsed++] = (room_address_t){
                .position = (uint8_t)position,
                .electric_slave = (uint8_t)(METER_ELECTRIC_BASE + position),
                .water_slave = (uint8_t)(METER_WATER_BASE + position),
            };
        }
    }
    *count = parsed;
    return true;
}

meter_role_t meter_address_role(unsigned address, unsigned *position)
{
    if (address == METER_NEW_ADDRESS) {
        return METER_ROLE_NEW;
    }
    if (address >= 2 && address <= METER_ELECTRIC_BASE) {
        return METER_ROLE_MAIN;
    }
    if (address > METER_ELECTRIC_BASE && address <= METER_ELECTRIC_BASE + METER_MAX_POSITION) {
        if (position != NULL) {
            *position = address - METER_ELECTRIC_BASE;
        }
        return METER_ROLE_ELECTRIC;
    }
    if (address > METER_WATER_BASE && address <= METER_WATER_BASE + METER_MAX_POSITION) {
        if (position != NULL) {
            *position = address - METER_WATER_BASE;
        }
        return METER_ROLE_WATER;
    }
    if (address == METER_WATER_BASE || (address > METER_WATER_BASE + METER_MAX_POSITION &&
                                        address <= METER_MAX_ADDRESS)) {
        return METER_ROLE_RESERVED;
    }
    return METER_ROLE_INVALID;
}

int meter_only_missing(const bool missing[], size_t count)
{
    int found = -1;

    for (size_t index = 0; index < count; ++index) {
        if (missing[index]) {
            if (found >= 0) {
                return -2;
            }
            found = (int)index;
        }
    }
    return found;
}
