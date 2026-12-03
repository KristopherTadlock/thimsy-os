// A cut-down excerpt of libretro/mame's src/osd/modules/input/input_retro.cpp (Input_Binding).
int button_mapping[] =
{
	RETROPAD_B,
	RETROPAD_A,
	RETROPAD_Y,
	RETROPAD_X,
	RETROPAD_L,
	RETROPAD_R
};

void Input_Binding(running_machine &machine)
{
   log_cb(RETRO_LOG_INFO, "NAME: %s\n", machine.system().name);

   button_mapping[0] = RETROPAD_B;
   button_mapping[1] = RETROPAD_A;
   button_mapping[2] = RETROPAD_Y;
   button_mapping[3] = RETROPAD_X;
   button_mapping[4] = RETROPAD_L;
   button_mapping[5] = RETROPAD_R;

   if (
         !core_stricmp(machine.system().name, "samsho2")    ||
         !core_stricmp(machine.system().parent, "samsho2")  ||
         !core_stricmp(machine.system().name, "tekken3")    ||
         !core_stricmp(machine.system().parent, "tekken3")
      )
   {
      /* Four-button layout B */
      button_mapping[0] = RETROPAD_Y;
      button_mapping[1] = RETROPAD_X;
      button_mapping[2] = RETROPAD_B;
      button_mapping[3] = RETROPAD_A;
   }
   else if (
              !core_stricmp(machine.system().name, "sf2") ||
              !core_stricmp(machine.system().parent, "sf2")
           )
   {
      /* 6-button fighting games */
      button_mapping[0] = RETROPAD_Y;
      button_mapping[1] = RETROPAD_X;
      button_mapping[2] = RETROPAD_L;
      button_mapping[3] = RETROPAD_B;
      button_mapping[4] = RETROPAD_A;
      button_mapping[5] = RETROPAD_R;
   }
   else if (
              core_filename_extract_base(machine.system().type.source(), true) == "neogeo" ||
              core_filename_extract_base(machine.system().type.source(), true) == "neopcb"
           )
   {
      // Generic Neo Geo profile (NEOGEO mini pad)
      button_mapping[0] = RETROPAD_Y;
      button_mapping[1] = RETROPAD_B;
      button_mapping[2] = RETROPAD_X;
      button_mapping[3] = RETROPAD_A;
      button_mapping[4] = RETROPAD_L;
      button_mapping[5] = RETROPAD_R;
   }
   else if (
              !core_stricmp(machine.system().name, "ehrgeiz") ||
              !core_stricmp(machine.system().parent, "ehrgeiz")
           )
   {
      button_mapping[0] = RETROPAD_B;
      button_mapping[1] = RETROPAD_Y;
      button_mapping[2] = RETROPAD_A;
      button_mapping[3] = RETROPAD_R;
      button_mapping[4] = RETROPAD_L;
      button_mapping[5] = RETROPAD_R2;
   }
}
