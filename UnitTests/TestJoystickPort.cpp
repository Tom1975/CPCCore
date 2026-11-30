#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Motherboard.h"
#include "JoystickPort.h"
#include "StandardJoystick.h"
#include "KeyboardHandler.h"

// The joystick connector (JoystickPort) : switches between the pins (matrix columns) and COM1 (row 9) or COM2
// (row 6) (docs/PERIPHERALS.md in SugarboxV2).

TEST(JoystickPort, JoystickOnCom1ClosesRow9)
{
   KeyboardHandler keyboard;
   keyboard.InitKeyboard();
   JoystickPort port;
   StandardJoystick joystick;
   keyboard.ConnectJoystickPort(&port);
   ASSERT_TRUE(port.Plug(&joystick, JoystickPort::kCom1));

   keyboard.JoystickAction(0, IKeyboardHandler::joy_up | IKeyboardHandler::joy_but2);
   EXPECT_EQ(0xFF, keyboard.GetKeyboardMap(9)) << "seen by the CPC on the next latch of the matrix (frame)";
   keyboard.ValidateKeyboardMap();
   EXPECT_EQ(0xFF & ~0x01 & ~0x20, keyboard.GetKeyboardMap(9));
   EXPECT_EQ(0xFF, keyboard.GetKeyboardMap(6));

   keyboard.JoystickAction(0, 0);
   keyboard.ValidateKeyboardMap();
   EXPECT_EQ(0xFF, keyboard.GetKeyboardMap(9));
}

TEST(JoystickPort, SameMappingOfTheHostButtonsAsBefore)
{
   StandardJoystick joystick;
   joystick.HostInput(IKeyboardHandler::joy_down | IKeyboardHandler::joy_left | IKeyboardHandler::joy_right);
   EXPECT_EQ(0x0E, joystick.Switches());
   joystick.HostInput(IKeyboardHandler::joy_but1);
   EXPECT_EQ(0x40, joystick.Switches());
   joystick.HostInput(IKeyboardHandler::joy_but2);
   EXPECT_EQ(0x20, joystick.Switches());
   joystick.HostInput(IKeyboardHandler::joy_but3);
   EXPECT_EQ(0x10, joystick.Switches());
}

TEST(JoystickPort, SecondJoystickTypesTheKeysOfRow6)
{
   KeyboardHandler keyboard;
   keyboard.InitKeyboard();
   JoystickPort port;
   StandardJoystick first, second;
   keyboard.ConnectJoystickPort(&port);
   ASSERT_TRUE(port.Plug(&first, JoystickPort::kCom1));

   // Nothing on COM2 : the host input for joystick 2 goes nowhere
   keyboard.JoystickAction(1, IKeyboardHandler::joy_up);
   keyboard.ValidateKeyboardMap();
   EXPECT_EQ(0xFF, keyboard.GetKeyboardMap(6));

   ASSERT_TRUE(port.Plug(&second, JoystickPort::kCom2));
   EXPECT_FALSE(port.Plug(&second, JoystickPort::kCom1)) << "COM1 is taken";
   keyboard.JoystickAction(1, IKeyboardHandler::joy_up);
   keyboard.ValidateKeyboardMap();
   EXPECT_EQ(0xFE, keyboard.GetKeyboardMap(6)) << "up of joystick 2 : the key '6'";
   EXPECT_EQ(0xFF, keyboard.GetKeyboardMap(9));

   // A key of row 6 pressed with it : both close the same row
   keyboard.KeyAction(6, 2, true);
   keyboard.ValidateKeyboardMap();
   EXPECT_EQ(0xFA, keyboard.GetKeyboardMap(6));

   ASSERT_TRUE(port.Unplug(JoystickPort::kCom2));
   keyboard.ValidateKeyboardMap();
   EXPECT_EQ(0xFB, keyboard.GetKeyboardMap(6));
}

TEST(JoystickPort, MachineHasAJoystickOnCom1)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = new EmulatorEngine();
   display.Init(false);
   display.Show(false);
   machine->SetDirectories(&dirImp);
   machine->SetLog(&log);
   machine->SetConfigurationManager(&conf_manager);
   machine->Init(&display, &soundFactory);
   machine->GetMem()->Initialisation();
   machine->LoadConfiguration("6128", "./TestConf.ini");
   machine->Reinit();

   Motherboard* board = machine->GetMotherboard();
   EXPECT_EQ(board->GetJoystick(0), board->GetJoystickPort()->Device(JoystickPort::kCom1));
   EXPECT_EQ(nullptr, board->GetJoystickPort()->Device(JoystickPort::kCom2));
   machine->GetKeyboardHandler()->JoystickAction(0, IKeyboardHandler::joy_right);
   machine->GetKeyboardHandler()->ValidateKeyboardMap();
   EXPECT_EQ(0xF7, machine->GetKeyboardHandler()->GetKeyboardMap(9));
   delete machine;
}
