#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Motherboard.h"
#include "JoystickPort.h"
#include "StandardJoystick.h"
#include "KeyboardHandler.h"
#include "AmxMouse.h"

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
   // Taken once a frame (KeyboardHandler::ValidateKeyboardMap)
   joystick.HostInput(IKeyboardHandler::joy_down | IKeyboardHandler::joy_left | IKeyboardHandler::joy_right);
   joystick.Latch();
   EXPECT_EQ(0x0E, joystick.Switches());
   joystick.HostInput(IKeyboardHandler::joy_but1);
   joystick.Latch();
   EXPECT_EQ(0x40, joystick.Switches());
   joystick.HostInput(IKeyboardHandler::joy_but2);
   joystick.Latch();
   EXPECT_EQ(0x20, joystick.Switches());
   joystick.HostInput(IKeyboardHandler::joy_but3);
   joystick.Latch();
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

// ---------------------------------------------------------------------------------------------------------------------
// AMX Mouse

TEST(AmxMouse, OneStepAPeriodOnEachAxis)
{
   AmxMouse mouse;
   mouse.PowerOn();
   mouse.HostMove(3, -2);
   EXPECT_EQ(AmxMouse::kPeriod, mouse.Tick());
   EXPECT_EQ(IJoystickDevice::kRight | IJoystickDevice::kUp, mouse.Switches());
   mouse.Tick();
   EXPECT_EQ(IJoystickDevice::kRight | IJoystickDevice::kUp, mouse.Switches());
   mouse.Tick();
   EXPECT_EQ(IJoystickDevice::kRight, mouse.Switches());
   mouse.Tick();
   EXPECT_EQ(0, mouse.Switches());

   mouse.HostMove(-1, 1);
   mouse.Tick();
   EXPECT_EQ(IJoystickDevice::kLeft | IJoystickDevice::kDown, mouse.Switches());
}

TEST(AmxMouse, ButtonsOnBits4To6AndBoundedMovement)
{
   AmxMouse mouse;
   mouse.HostButtons(AmxMouse::kLeftButton | AmxMouse::kMiddleButton);
   EXPECT_EQ(0x50, mouse.Switches());
   mouse.HostButtons(AmxMouse::kRightButton);
   EXPECT_EQ(0x20, mouse.Switches());

   mouse.HostMove(1000, -1000);
   EXPECT_EQ(64, mouse.PendingX());
   EXPECT_EQ(-64, mouse.PendingY());
}

TEST(AmxMouse, RowNineFollowsTheInterfaceBetweenTwoFrames)
{
   KeyboardHandler keyboard;
   keyboard.InitKeyboard();
   JoystickPort port;
   AmxMouse mouse;
   keyboard.ConnectJoystickPort(&port);
   ASSERT_TRUE(port.Plug(&mouse, JoystickPort::kCom1));
   EXPECT_TRUE(port.HasClock());
   keyboard.ValidateKeyboardMap();

   mouse.HostMove(1, 0);
   port.Tick(0);
   EXPECT_EQ(0xF7, keyboard.GetKeyboardMap(9)) << "no frame latch needed : the interface drives the pin";
   port.Tick(AmxMouse::kPeriod);
   EXPECT_EQ(0xFF, keyboard.GetKeyboardMap(9));
}

TEST(AmxMouse, MachineClocksTheInterface)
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
   machine->SetFixedSpeed(true);
   machine->SetSpeedLimit(EmulatorEngine::E_FULL);
   for (int i = 0; i < 20; ++i)
      machine->RunTimeSlice();

   Motherboard* board = machine->GetMotherboard();
   EXPECT_FALSE(board->HasClockedDevices());
   ASSERT_TRUE(board->SetJoystickDevice(JoystickPort::kCom1, "amx_mouse"));
   EXPECT_TRUE(board->HasClockedDevices());

   board->GetAmxMouse()->HostMove(40, 0);
   for (int i = 0; i < 2; ++i)
      machine->RunTimeSlice();
   // 300 steps a second at most : some steps are out, not all of them after 2 slices
   const int left = board->GetAmxMouse()->PendingX();
   EXPECT_LT(left, 40);
   EXPECT_GT(left, 0);
   for (int i = 0; i < 20; ++i)
      machine->RunTimeSlice();
   EXPECT_EQ(0, board->GetAmxMouse()->PendingX());

   // The mouse the host moves : the AMX Mouse on COM1, else the USB mouse of an Albireo plugged
   EXPECT_EQ(static_cast<IHostMouse*>(board->GetAmxMouse()), board->PluggedMouse());
   ASSERT_TRUE(board->SetJoystickDevice(JoystickPort::kCom1, "joystick"));
   EXPECT_EQ(nullptr, board->PluggedMouse());
   ASSERT_TRUE(board->GetAlbireo()->SetSetting("UsbPort", "Mouse"));
   EXPECT_EQ(nullptr, board->PluggedMouse()) << "the card is not plugged";
   ASSERT_TRUE(board->SetExpansionChain({ "albireo" }));
   EXPECT_EQ(static_cast<IHostMouse*>(&board->GetAlbireo()->Mouse()), board->PluggedMouse());
   delete machine;
}
