// Ports defined in another file of the same folder (INPUT_PORTS_EXTERN in MAME), for
// tools/arcade-inputs/mame_portnames.py's tests.

#include "emu.h"

INPUT_PORTS_START( shared )
	PORT_START("IN0")
	PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("1P Fire")
	PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_BUTTON2 ) PORT_NAME("P1 Button 2")
	PORT_BIT( 0x04, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("P2 Fire")
INPUT_PORTS_END
