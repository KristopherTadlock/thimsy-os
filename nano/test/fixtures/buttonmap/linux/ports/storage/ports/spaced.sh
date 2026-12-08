#!/bin/bash
# A port whose map has a space in its name: the word before ".gptk" is cut at the space.
GAMEDIR="/$directory/ports/spaced"
cd $GAMEDIR
$GPTOKEYB "MyGame" -c "$GAMEDIR/My Game.gptk" &
./MyGame
