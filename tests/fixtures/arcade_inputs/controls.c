/* A made-up file in the shape of mame2003-plus's src/controls.c (one labeller per set). The names
 * below are placeholders: the generator must never copy a name into the table. */
const struct ControlInfo sf2_ctrl =
{
  false, /* 45_degree_rotation for joystick(s) */
  false, /* alternating_controls */
  true, /* mirrored_controls */
  "Placeholder prose that must never reach the table.", /* control_details */
  &sf2_get_ctrl_name
};

const char *sf2_get_ctrl_name(int type)
{
  switch(type)
  {
    case IPT_BUTTON1: return BTN1 "PlaceholderNameOne";
    case IPT_BUTTON2: return BTN2 "PlaceholderNameTwo";
    case IPT_BUTTON6: return BTN6 "PlaceholderNameSix";
    case IPT_JOYSTICK_UP: return "PlaceholderUp";
  } /* end of switch */

  return "";
}

const struct ControlInfo neogeo_ctrl =
{
  false, false, true, "",
  &neogeo_get_ctrl_name
};

const char *neogeo_get_ctrl_name(int type)
{
  switch(type)
  {
    case IPT_BUTTON1: return BTN1 "PlaceholderA";
    case IPT_BUTTON4: return BTN4 "PlaceholderD";
  } /* end of switch */

  return "";
}

const struct ControlInfo a1942_ctrl =
{
  false, false, true, "",
  &a1942_get_ctrl_name
};

const char *a1942_get_ctrl_name(int type)
{
  switch(type)
  {
    case IPT_BUTTON2: return BTN2 "PlaceholderLoop";
  } /* end of switch */

  return "";
}
