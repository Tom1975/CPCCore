#pragma once
#include <memory.h>

#include "IConfiguration.h"
#include "IDirectories.h"
#include "IKeyboard.h"

#define SCANCODE_MAP_SIZE 0x200

class KeyboardHandler : public IKeyboard, public IKeyboardHandler
{
public:

   // Types
   typedef struct {
      unsigned int scan_code;
      unsigned int scan_code_alt;
      char c;
      char c_alt;
      char c_upper;
      char c_upper_alt;
      char ctrl_c;
      char ctrl_upper_c;
   } Key;
   
   typedef Key Keymap[10][8];

   struct RawToCPC
   {
      int line_number;
      unsigned char bit;
   };

   RawToCPC raw_to_cpc_map_[SCANCODE_MAP_SIZE]; // 0x100 = extended key
   unsigned char dead_key_[SCANCODE_MAP_SIZE];
   unsigned char raw_to_functions_[SCANCODE_MAP_SIZE];

   KeyboardHandler();
   virtual ~KeyboardHandler(void);

   virtual void Init(bool* register_replaced);
   virtual void SetDirectories(IDirectories * dir) {directories_ = dir;   };
   virtual void SetConfigurationManager(IConfiguration * configuration_manager) { configuration_manager_ = configuration_manager; }

   // Actions
   virtual const char* GetKeyboardConfig ();
   KeyboardHandler::Keymap& GetKeyboardMap() { return keyboard_map_; }

   // Return current Keyboard map validated
   virtual void ValidateKeyboardMap();
   unsigned char GetKeyboardMap(int index);

   static bool LoadScanCodeToMatrix(const char* path, RawToCPC* char_map, unsigned char* keyboard_lines, Keymap* keyboard_map, unsigned char* raw_to_functions);

   virtual void LoadKeyboardMap (const char * config);
   Key GetKeyValues ( const char* config, unsigned int line, unsigned int bit );

   Key GetKey (unsigned int line, unsigned int bit){return keyboard_map_[line][bit];};
   void SetKey (unsigned int line, unsigned int bit, Key key){ keyboard_map_[line][bit] = key;};

   unsigned int GetScanCode ( unsigned int line, unsigned int bit){return keyboard_map_[line][bit].scan_code ;}
   void SetScanCode ( unsigned int line, unsigned int bit, unsigned short scanCode){keyboard_map_[line][bit].scan_code = scanCode ;}

   unsigned int GetScanCodeAlternate ( unsigned int line, unsigned int bit){return keyboard_map_[line][bit].scan_code_alt ;}
   void SetScanCodeAlternate ( unsigned int line, unsigned int bit, unsigned short scanCode){keyboard_map_[line][bit].scan_code_alt = scanCode ;}

   virtual void CharPressed (char c) ;
   // True if CharPressed types 'c' with SHIFT and the key types another character without it
   bool CharUsesShift(char c) const;
   virtual void CharReleased (char c) ;
   // Presses or releases the key at (line, bit) of the matrix, whatever the layout
   void KeyAction (unsigned int line, unsigned int bit, bool pressed);
   // Key that types 'c' with the current layout : the main keyboard first, then the keypad and
   // function keys (lines 0 and 1, f4 on line 2 bit 4). 'shift' tells if SHIFT goes with it.
   bool FindCharKey (char c, unsigned int& line, unsigned int& bit, bool& shift) const;

   virtual void SendScanCode ( unsigned int, bool pressed );
   virtual bool IsDeadKey(unsigned int);


   // Host input for the joystick plugged on COM1 (joy 0) or COM2 (joy 1) ; nothing plugged there : no effect
   virtual void JoystickAction (unsigned int joy, unsigned int action);
   void ConnectJoystickPort(JoystickPort* port) override { joystick_port_ = port; }

   // A GX4000 is a console: only the Pause button (line 3 bit 3) and the two
   // joysticks (lines 6 and 9) are wired to the matrix, every other line reads
   // as no key pressed. Set from the machine type, see GetKeyboardMap.
   void SetConsoleWiring(bool console_wiring) { console_wiring_ = console_wiring; }

   void ForceKeyboardState ( unsigned char key_states[10]){ memcpy (keyboard_lines_, key_states, 10 );};
   unsigned char* GetKeyboardState () {return keyboard_lines_cached_;};
   unsigned char* GetRealKeyboardState() { return keyboard_lines_; };

   void InitKeyboard ();

protected :

   /////////////////////////////////
   // Keyboard   
   Keymap keyboard_map_;

   bool* register_replaced_;
   JoystickPort* joystick_port_ = nullptr;

   // Keyboard definition
   unsigned char keyboard_lines_ [10];
   unsigned char keyboard_lines_cached_ [10];

   // GX4000 wiring: most of the matrix is not connected.
   bool console_wiring_ = false;


   void CharAction(char c, bool pressed) ;

   char keyboard_config_ [32];


   IConfiguration * configuration_manager_;
   IDirectories * directories_;
};

