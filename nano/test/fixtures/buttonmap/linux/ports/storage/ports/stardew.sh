#!/bin/bash
# A PortMaster launch script (excerpt), as ports lay themselves out.
controlfolder="/opt/system/Tools/PortMaster"
source $controlfolder/control.txt
get_controls
GAMEDIR="/$directory/ports/stardew"
cd $GAMEDIR
$GPTOKEYB "StardewModdingAPI" -c "$GAMEDIR/stardew.gptk" &
./StardewModdingAPI
