#pragma once

#include <string>
#include <filesystem>

class SugarboxInitialisation
{
public:
   // Element of configuration
   bool _debug_start;
   bool _no_show;
   std::string _hardware_configuration;
   std::filesystem::path _script_to_run;
   bool _script_full_speed = false;   // the script runs as fast as possible, not at the speed of the emulation
   std::filesystem::path _cart_inserted;
   std::string _dbs_server;

};

