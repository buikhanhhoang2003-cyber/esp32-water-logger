#include <assert.h>
#include <stddef.h>

#include "components/meter/meter.h"

int main(void)
{
    room_address_t rooms[METER_MAX_ROOMS] = {0};
    size_t count = 0;
    unsigned position = 0;

    assert(meter_parse_positions("1-3", rooms, METER_MAX_ROOMS, &count) && count == 3);
    assert(rooms[0].position == 1 && rooms[0].electric_slave == 11 && rooms[0].water_slave == 51);
    assert(rooms[2].position == 3 && rooms[2].electric_slave == 13 && rooms[2].water_slave == 53);
    assert(meter_parse_positions("7,2-3,39", rooms, METER_MAX_ROOMS, &count) && count == 4);
    assert(rooms[0].position == 2 && rooms[2].position == 7 && rooms[3].electric_slave == 49 &&
           rooms[3].water_slave == 89);
    assert(meter_parse_positions("5", rooms, METER_MAX_ROOMS, &count) && count == 1 && rooms[0].electric_slave == 15);
    assert(meter_parse_positions("1-16", rooms, METER_MAX_ROOMS, &count) && count == 16);
    assert(!meter_parse_positions("1-17", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("0", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("40", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1,1", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1-3,2", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("3-1", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1-", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1,", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1:2", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1 ,2", rooms, METER_MAX_ROOMS, &count));
    assert(!meter_parse_positions("1", rooms, 0, &count));
    assert(!meter_parse_positions("1", rooms, METER_MAX_ROOMS, NULL));

    assert(meter_address_role(1, NULL) == METER_ROLE_NEW);
    assert(meter_address_role(2, NULL) == METER_ROLE_MAIN && meter_address_role(10, NULL) == METER_ROLE_MAIN);
    assert(meter_address_role(17, &position) == METER_ROLE_ELECTRIC && position == 7);
    assert(meter_address_role(89, &position) == METER_ROLE_WATER && position == 39);
    assert(meter_address_role(50, NULL) == METER_ROLE_RESERVED && meter_address_role(99, NULL) == METER_ROLE_RESERVED);
    assert(meter_address_role(0, NULL) == METER_ROLE_INVALID && meter_address_role(100, NULL) == METER_ROLE_INVALID);

    bool none[3] = {false, false, false};
    bool one[3] = {false, true, false};
    bool two[3] = {true, false, true};
    assert(meter_only_missing(none, 3) == -1);
    assert(meter_only_missing(one, 3) == 1);
    assert(meter_only_missing(two, 3) == -2);
    return 0;
}
