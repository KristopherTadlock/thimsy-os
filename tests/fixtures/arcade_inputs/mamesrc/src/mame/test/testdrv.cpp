// Excerpts in the shape of MAME 0.289's drivers (src/mame/capcom/cps1.cpp, sega/segaorun.cpp ...),
// cut down for tools/arcade-inputs/mame_portnames.py's tests. Not MAME's text; the macros are MAME's.

#include "emu.h"
#include "testdrv.h"

/* A commented-out field is not a field:
	PORT_BIT( 0x0080, IP_ACTIVE_LOW, IPT_BUTTON4 ) PORT_NAME("P1 Hidden")
*/

// The kicks, as a driver's own macro (a parameter for the player).
#define TEST_KICKS(p) \
	PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON4 ) PORT_NAME("P" #p " Short Kick") PORT_PLAYER(p) \
	PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_BUTTON5 ) PORT_NAME("P" #p " Forward Kick") PORT_PLAYER(p) \
	PORT_BIT( 0x04, IP_ACTIVE_LOW, IPT_BUTTON6 ) PORT_NAME("P" #p " Roundhouse Kick") PORT_PLAYER(p)

static INPUT_PORTS_START( test_3b )
	PORT_START("IN1")
	PORT_BIT( 0x0001, IP_ACTIVE_LOW, IPT_JOYSTICK_RIGHT ) PORT_8WAY PORT_PLAYER(1)
	PORT_BIT( 0x0010, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_PLAYER(1)
	PORT_BIT( 0x0020, IP_ACTIVE_LOW, IPT_BUTTON2 ) PORT_PLAYER(1)
	PORT_BIT( 0x0040, IP_ACTIVE_LOW, IPT_BUTTON3 ) PORT_PLAYER(1)
	PORT_BIT( 0x1000, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_PLAYER(2)
	PORT_BIT( 0x2000, IP_ACTIVE_LOW, IPT_BUTTON2 ) PORT_PLAYER(2)
INPUT_PORTS_END

// PORT_INCLUDE, then PORT_MODIFY names the punches (a new field on the same bits replaces the
// old one); player 2's names never reach player 1's panel.
static INPUT_PORTS_START( fighter )
	PORT_INCLUDE( test_3b )

	PORT_MODIFY("IN1")
	PORT_BIT( 0x0010, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("P1 Jab Punch") PORT_PLAYER(1)
	PORT_BIT( 0x0020, IP_ACTIVE_LOW, IPT_BUTTON2 ) PORT_NAME("P1 Strong Punch") PORT_PLAYER(1)
	PORT_BIT( 0x0040, IP_ACTIVE_LOW, IPT_BUTTON3 ) PORT_NAME("P1 Fierce Punch") PORT_PLAYER(1)
	PORT_BIT( 0x1000, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("P2 Jab Punch") PORT_PLAYER(2)

	PORT_START("IN2")
	TEST_KICKS(1)
	TEST_KICKS(2)
INPUT_PORTS_END

// Button 3 taken away by a dip switch on its bit, after a PORT_MODIFY: two buttons left.
static INPUT_PORTS_START( twobutton )
	PORT_INCLUDE( test_3b )

	PORT_MODIFY("IN1")
	PORT_DIPNAME( 0x0040, 0x0040, "Unused" )
	PORT_DIPSETTING(      0x0040, DEF_STR( Off ) )
INPUT_PORTS_END

// No names at all: generic.
static INPUT_PORTS_START( noname )
	PORT_INCLUDE( test_3b )
INPUT_PORTS_END

// OutRun's shape: no joystick, the gear is button 3 and the only button; the pedals.
static INPUT_PORTS_START( driver )
	PORT_START("SERVICE")
	PORT_BIT( 0x08, IP_ACTIVE_LOW, IPT_START1 )
	PORT_BIT( 0x10, IP_ACTIVE_HIGH, IPT_BUTTON3 ) PORT_NAME("Gear Shift") PORT_TOGGLE
	PORT_BIT( 0x40, IP_ACTIVE_LOW, IPT_COIN1 )

	PORT_START("ADC.0")
	PORT_BIT( 0xff, 0x80, IPT_PADDLE ) PORT_MINMAX(0x20,0xe0) PORT_SENSITIVITY(100) PORT_KEYDELTA(4)

	PORT_START("ADC.1")
	PORT_BIT( 0xff, 0x00, IPT_PEDAL ) PORT_MINMAX(0x00,0xff) PORT_SENSITIVITY(100) PORT_KEYDELTA(20)

	PORT_START("ADC.2")
	PORT_BIT( 0xff, 0x00, IPT_PEDAL2 ) PORT_NAME("Brake Pedal") PORT_MINMAX(0x00,0xff)
INPUT_PORTS_END

// Two fields for one button that disagree (a condition picks one): not sure, generic.
static INPUT_PORTS_START( conflict )
	PORT_START("IN1")
	PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("Shot") PORT_CONDITION("DSW", 0x80, EQUALS, 0x80)
	PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("Bomb") PORT_CONDITION("DSW", 0x80, EQUALS, 0x00)
	PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_BUTTON2 ) PORT_NAME("P1 Bomb")
INPUT_PORTS_END

//    YEAR  NAME        PARENT    MACHINE  INPUT      CLASS        INIT        MONITOR  COMPANY  FULLNAME   FLAGS
GAME( 1991, fighter,    0,        test,    fighter,   test_state,  empty_init, ROT0,    "Test",  "Fighter", MACHINE_SUPPORTS_SAVE )
GAME( 1991, fighterj,   fighter,  test,    fighter,   test_state,  empty_init, ROT0,    "Test",  "Fighter (Japan)", MACHINE_SUPPORTS_SAVE )
GAME( 1990, twobutton,  0,        test,    twobutton, test_state,  empty_init, ROT0,    "Test",  "Two buttons", MACHINE_SUPPORTS_SAVE )
GAME( 1990, noname,     0,        test,    noname,    test_state,  empty_init, ROT0,    "Test",  "No names", MACHINE_SUPPORTS_SAVE )
GAMEL( 1986, driver,    0,        test,    driver,    test_state,  empty_init, ROT0,    "Test",  "Driver", MACHINE_SUPPORTS_SAVE, layout_test )
GAME( 1992, conflict,   0,        test,    conflict,  test_state,  empty_init, ROT270,  "Test",  "Conflict", MACHINE_SUPPORTS_SAVE )
GAME( 1992, other,      0,        test,    shared,    test_state,  empty_init, ROT0,    "Test",  "Other file's ports", MACHINE_SUPPORTS_SAVE )
GAME( 1992, devices,    0,        test,    0,         test_state,  empty_init, ROT0,    "Test",  "Ports from devices", MACHINE_SUPPORTS_SAVE )
