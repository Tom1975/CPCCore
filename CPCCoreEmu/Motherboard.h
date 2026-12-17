#pragma once

#include <memory>
#include <string>
#include <vector>

#include "Z80_Full.h"
#include "Sig.h"
#include "Asic.h"
#include "DMA.h"
#include "MultifaceII.h"
#include "SoundMixer.h"
#include "PlayCity.h"
#include "DMA.h"
#include "Bus.h"
#include "IPlayback.h"
#include "PrinterPort.h"
#include "IdlePrinter.h"
#include "Dmp2000.h"
#include "Digiblaster.h"
#include "Albireo.h"
#include "SpeechSynthesiser.h"
#include "M4Board.h"
#include "JoystickPort.h"
#include "StandardJoystick.h"
#include "AmxMouse.h"
#include "LightPen.h"
#include "LightGuns.h"
#include "RomBoard.h"
#include "HackIt.h"
#include "Symbiface2.h"
#include "DskTypeManager.h"

#include "Breakpoint.h"
#include "GateArray.h"


class NetList : public IClockable
{
public:
   NetList(bool* signal) :signal_(signal) {};
   virtual unsigned int Tick() { if (signal_)*signal_ = true; return 1; }

private:
   bool* signal_;
};

// CURSOR output of the CRTC, wired to the expansion connector
class CursorLine : public IClockable
{
public:
   explicit CursorLine(ExpansionPort* port) : port_(port)
   {}
   virtual unsigned int Tick() { port_->Cursor(); return 1; }
protected:
   ExpansionPort* port_;
};

class ISupervisor
{
public:
   virtual void EmulationStopped() = 0;
   virtual void SetEfficience(double p) = 0;
   virtual void RefreshRunningData() = 0;
};

class Motherboard : public IMachine
{
   // Reads and restores the scheduler state, which is deliberately not part of
   // the public surface: nothing outside a save state has any business with it.
   friend class MachineState;

public:

   ///////////////////////////////////////
   // CTor / DTor
   Motherboard(SoundMixer* sound_mixer, IKeyboardHandler* keyboard_handler);
   virtual ~Motherboard();

   ///////////////////////////////////////
   // Init the motherboard & emulation
   void InitMotherbard(ILog *log, IPlayback * sna_handler, IDisplay* display, IFdcNotify* notifier, IDirectories * directories, IConfiguration * configuration_manager);
   virtual void SetSupervisor(ISupervisor* supervisor) { supervisor_ = supervisor; }
   virtual void SetConfigurationManager(IConfiguration * configuration_manager) {
      psg_.SetConfigurationManager(configuration_manager);//keyboardhandler_.SetConfigurationManager(configuration_manager);
   }
   virtual void SetDirectories(IDirectories * /*dir*/) {}
   void SetLog(ILog* log) { fdc_.SetLog(log); crtc_.SetLog(log); signals_.SetLog(log); ppi_.SetLog(log); }
   void SetNotifier(IFdcNotify* notifier) { fdc_.SetNotifier(notifier); tape_.SetNotifier(notifier); }
   
   ///////////////////////////////////////
   // Breakpoints
   void CleanBreakpoints();
   void AddBreakpoint(unsigned short addr);
   void ChangeBreakpoint(unsigned short  old_bp, unsigned short new_bp);
   void RemoveBreakpoint(unsigned short addr);
   bool HasBreakpoint(unsigned short addr) const {
      for (unsigned int i = 0; i < breakpoint_index_; i++) {
         if (breakpoint_list_[i] == addr) return true;
      }
      return false;
   }
   void SetStepTo(unsigned short addr) { stop_pc_ = addr; step_ = true; remember_step_ = true; }
   void SetStepOver() { step_ = true; remember_step_ = false; }
   
   void SetGenericBreakpoint(IBreakpoint* generic_breakpoint) { generic_breakpoint_ = generic_breakpoint;}
   // Configuration
   void SetPlus(bool plus);
   bool IsPLUS() { return plus_; }
   void SetMachineType(int type) { type_machine_ = type; }
   int GetMachineType() { return type_machine_; }

   ///////////////////////////////////////
   // Get machine info
   Memory* GetMem() { return &memory_; };
   Asic* GetAsic() { return &asic_; }
   Ay8912* GetPSG() { return &psg_; };
   CRTC* GetCRTC() { return &crtc_; }
   GateArray* GetVGA() { return &vga_; }
   FDC* GetFDC() { return &fdc_; };
   CTape* GetTape() { return &tape_; };
   Monitor* GetMonitor() { return &monitor_; }
   PPI8255* GetPPI() { return &ppi_; }
   CSig* GetSig() { return &signals_; }
   Z80* GetProc() { return &z80_; };
   // Printer connector, and the devices that can be plugged into it
   PrinterPort* GetPrinterPort() { return &printer_port_; }
   IdlePrinter* GetIdlePrinter() { return &idle_printer_; }
   Dmp2000* GetDmp2000() { return &dmp2000_; }
   Digiblaster* GetDigiblaster() { return &digiblaster_; }
   // Joystick connector, and the two joysticks (COM1, then COM2 through the pass-through of the first)
   JoystickPort* GetJoystickPort() { return &joystick_port_; }
   // Devices with their own clock on the connectors : the run loops tick them
   bool HasClockedDevices() const { return expansion_port_.HasDevices() || joystick_port_.HasClock(); }
   void TickDevices(unsigned int now)
   {
      expansion_port_.Tick(now);
      joystick_port_.Tick(now);
   }
   void RebaseDevices(unsigned int elapsed)
   {
      expansion_port_.Rebase(elapsed);
      joystick_port_.Rebase(elapsed);
   }
   StandardJoystick* GetJoystick(int index) { return &joysticks_[index & 1]; }
   // Printer cable plugged or not : unplugged, nothing drives BUSY and the PPI reads it high
   // (port B bit 6, PPI8255::ComposePortB)
   void ConnectPrinter(bool connected)
   {
      printer_port_.Unplug();
      if (connected) printer_port_.Plug(&idle_printer_);
   }
   PlayCity* GetPlayCity() { return &play_city_; }
   MultifaceII* GetMultiface() { return &multiface2_; }
   Albireo* GetAlbireo() { return &albireo_; }
   AmstradSsa1* GetSsa1() { return &ssa1_; }
   DkTronicsSpeech* GetDkSpeech() { return &dk_speech_; }
   M4Board* GetM4Board() { return &m4_board_; }
   HackIt* GetHackIt() { return &hackit_; }
   Symbiface2* GetSymbiface2() { return &symbiface2_; }

   // Device catalogue : the devices of each connector, found by their identifier (configuration, saved states).
   // The Set* functions plug what is asked in this order, hot plug included ; a configuration already in place is
   // left as is (the devices keep their state). An unknown identifier is skipped and makes them return false.
   // Every device each connector can take (catalogue order : the order the UI shows them)
   std::vector<IExpansionDevice*> ExpansionCatalog()
   {
      std::vector<IExpansionDevice*> catalog = { &play_city_, &multiface2_, &rom_board_, &light_pen_, &magnum_phaser_,
                                                      &albireo_, &m4_board_, &ssa1_, &dk_speech_, &hackit_, &symbiface2_ };
      for (const auto& device : defined_devices_) catalog.push_back(device.get());
      return catalog;
   }
   // A device described by a definition file (DeviceDefinition.h), added at the end of the expansion catalogue.
   // False, with the reason, when its identifier is already the one of a device.
   bool AddDefinedDevice(std::unique_ptr<IExpansionDevice> device, std::string& error);
   // The devices added so far (unplugged from the connector when they are removed)
   const std::vector<std::unique_ptr<IExpansionDevice>>& DefinedDevices() const { return defined_devices_; }
   std::vector<IPrinterDevice*> PrinterCatalog() { return { &idle_printer_, &dmp2000_, &digiblaster_ }; }
   // COM1 takes a joystick or the AMX Mouse, COM2 the second joystick
   std::vector<IJoystickDevice*> JoystickCatalog(int common)
   {
      if ((common & 1) == 0) return { &joysticks_[0], &amx_mouse_, &west_phaser_, &gunstick_ };
      return { &joysticks_[1] };
   }
   AmxMouse* GetAmxMouse() { return &amx_mouse_; }
   // The mouse the host moves now : the AMX Mouse on COM1, else the USB mouse of an Albireo plugged, else the PS/2
   // mouse of a SYMBiFACE II plugged ; nullptr when none
   IHostMouse* PluggedMouse()
   {
      if (joystick_port_.Device(JoystickPort::kCom1) == &amx_mouse_) return &amx_mouse_;
      if (expansion_port_.IsPlugged(&albireo_) && albireo_.PluggedMouse() != nullptr) return albireo_.PluggedMouse();
      if (expansion_port_.IsPlugged(&symbiface2_)) return &symbiface2_;
      return nullptr;
   }
   LightPen* GetLightPen() { return &light_pen_; }
   MagnumPhaser* GetMagnumPhaser() { return &magnum_phaser_; }
   RomBoard* GetRomBoard() { return &rom_board_; }
   // AUX socket (CPC Plus / GX4000 only)
   AuxPort* GetAuxPort() { return &aux_port_; }
   TrojanPhazer* GetTrojanPhazer() { return &trojan_phazer_; }
   std::vector<IAuxDevice*> AuxCatalog() { return { &trojan_phazer_ }; }
   IAuxDevice* FindAuxDevice(const std::string& id)
   {
      for (IAuxDevice* device : AuxCatalog())
         if (id == device->Id()) return device;
      return nullptr;
   }
   // "" : nothing plugged. False for a device on a machine without the socket (not a Plus).
   bool SetAuxDevice(const std::string& id);
   std::string GetAuxDeviceId() const { return aux_port_.Device() != nullptr ? aux_port_.Device()->Id() : std::string(); }
   JoystickLightGun* GetWestPhaser() { return &west_phaser_; }
   JoystickLightGun* GetGunstick() { return &gunstick_; }
   // The light sensors plugged now (light pen, light guns) : the host aims them
   std::vector<ILightSensor*> PluggedLightSensors()
   {
      std::vector<ILightSensor*> sensors;
      if (expansion_port_.IsPlugged(&light_pen_)) sensors.push_back(&light_pen_);
      if (expansion_port_.IsPlugged(&magnum_phaser_)) sensors.push_back(&magnum_phaser_);
      IJoystickDevice* com1 = joystick_port_.Device(JoystickPort::kCom1);
      if (com1 == &west_phaser_) sensors.push_back(&west_phaser_);
      if (com1 == &gunstick_) sensors.push_back(&gunstick_);
      if (aux_port_.IsPresent() && aux_port_.Device() == &trojan_phazer_) sensors.push_back(&trojan_phazer_);
      return sensors;
   }
   // Every device of every connector, each once (the two joysticks share their identifier : both are listed), in the
   // order of the catalogues : expansion, printer, joystick, AUX
   std::vector<IDevice*> AllDevices();
   // The devices with this identifier (two for "joystick"), none if unknown
   std::vector<IDevice*> FindDevices(const std::string& id);
   IDevice* FindDevice(const std::string& id)
   {
      const std::vector<IDevice*> devices = FindDevices(id);
      return devices.empty() ? nullptr : devices.front();
   }
   // The device works with this machine (MachineSettings::HardwareType of the machine now)
   bool WorksHere(const IDevice* device) const { return device != nullptr && device->WorksWith(type_machine_); }
   IExpansionDevice* FindExpansionDevice(const std::string& id);
   IPrinterDevice* FindPrinterDevice(const std::string& id);
   IJoystickDevice* FindJoystickDevice(const std::string& id, int common);
   bool SetExpansionChain(const std::vector<std::string>& ids);
   bool SetPrinterDevice(const std::string& id);          // "" : nothing plugged
   bool SetJoystickDevice(int common, const std::string& id);
   std::vector<std::string> GetExpansionChain() const;
   std::string GetPrinterDeviceId() const;
   std::string GetJoystickDeviceId(int common) const;
   // Expansion connector : plug / unplug cards between two run slices (hot plug allowed)
   ExpansionPort* GetExpansionPort() { return &expansion_port_; }
   DMA* GetDMA(int i) { return &dma_[i]; }
   IKeyboardHandler * GetKeyboardHandler() { return keyboardhandler_; }

   ///////////////////////////////////////
   // Use the machine
   // Power off then on : the RAM content is lost
   void OnOff();
   // RESET line : the chips restart, the RAM keeps its content
   void Reset();
   void Resync();
   void ForceTick(IComponent* component, int ticks);
   // Restart a component's period from now, whatever was elapsed (snapshot load)
   void SetTickPeriod(IComponent* component, int ticks);
   //void StartOptimized(unsigned int nb_cycles);


   template <bool tape_present, bool fdc_present, bool components_present>
   void StartOptimizedPlus(unsigned int nb_cycles);
   int DebugNew(unsigned int nb_cycles);
   int DebugOpcodes(unsigned int& nb_opcodes);

   unsigned char* GetCartridge(int index) { return memory_.GetCartridge(index); }
   void EjectCartridge() {memory_.EjectCartridge(); }

   unsigned char* GetRamBuffer() { return memory_.GetRamBuffer(); }

   void ResetCounter() { counter_ = 0; }
   void InitStartOptimized();
   void InitStartOptimizedPlus();

   bool run_;
   bool step_in_;
   bool step_;

protected:
   // Common part of OnOff and Reset, once the memory is handled
   void ResetChips();

   IKeyboardHandler* keyboardhandler_;

   // Debug & running attributes
   unsigned int stop_pc_;
   bool remember_step_;
   unsigned int counter_;

   // Speed handling
   unsigned int speed_percent_;

   // Breakpoint generic
   IBreakpoint* generic_breakpoint_;
   // Max 10 breakpoints
   unsigned short breakpoint_list_[NB_BP_MAX];
   unsigned int breakpoint_index_;

   ISupervisor* supervisor_;

   // Specific configuration
   bool plus_;
   // MachineSettings::HardwareType. Kept here rather than on EmulatorEngine so
   // that the components and CSnapshot, which only ever see a Motherboard, can
   // reach it.
   int type_machine_;

   // Inner hardware
   Bus address_bus_;
   Bus data_bus_;
   Memory memory_;
   Ay8912 psg_;
   NetList netlist_nmi_;
   ExpansionPort expansion_port_;
   PlayCity play_city_;
   CursorLine cursor_line_;

   Z80 z80_;
   CSig signals_;
   Asic asic_;
   DMA dma_[3];
   GateArray vga_;
   //VideoGateArray gate_array;
   CRTC crtc_;
   PPI8255 ppi_;
   Monitor monitor_;
   CTape tape_;
   FDC fdc_;
   MultifaceII multiface2_;
   Albireo albireo_;
   AmstradSsa1 ssa1_;
   DkTronicsSpeech dk_speech_;
   M4Board m4_board_;
   HackIt hackit_;
   Symbiface2 symbiface2_;
   
   PrinterPort printer_port_;
   IdlePrinter idle_printer_;
   Dmp2000 dmp2000_;
   Digiblaster digiblaster_;
   JoystickPort joystick_port_;
   StandardJoystick joysticks_[2];
   AmxMouse amx_mouse_;
   LightPen light_pen_;
   bool light_sensors_added_ = false;
   MagnumPhaser magnum_phaser_;
   RomBoard rom_board_;
   // Devices of the definition files
   std::vector<std::unique_ptr<IExpansionDevice>> defined_devices_;
   AuxPort aux_port_;
   TrojanPhazer trojan_phazer_;
   JoystickLightGun west_phaser_{ "west_phaser", "Loriciel West Phaser", IJoystickDevice::kUp, IJoystickDevice::kFireBit5 };
   JoystickLightGun gunstick_{ "gunstick", "MHT Gunstick", IJoystickDevice::kDown, IJoystickDevice::kFireBit4 };

   DskTypeManager disk_type_manager_;

   // Running the emulation
   IComponent * component_list_[10]; // Used to avoid allocation
   unsigned int component_elapsed_time_[32];
   // A run loop is running : its deadlines are in local copies
   bool running_ = false;
   // /RESET pulled by a card of the expansion connector : the reset, applied by the run loop after the Z80 cycle (the
   // card pulls it during an OUT, in the middle of the instruction)
   bool expansion_reset_pending_ = false;
   void ApplyExpansionReset();
   // ForceTick asked for the tape during a run loop, applied by the loop after the Z80 cycle
   bool tape_force_pending_ = false;
   int tape_force_ticks_ = 0;
   void ApplyTapeForce(unsigned int& deadline, unsigned int now);
   static void ShortenTickPeriod(IComponent* component, unsigned int& deadline, unsigned int now, int ticks);

   int nb_components_;
   int z80_index_;

};


#define  RUN_COMPOSANT_N(c,v) if (v <= next_cycle ) v += c.Tick ();

template <bool tape_present, bool fdc_present, bool components_present>
void Motherboard::StartOptimizedPlus(unsigned int nb_cycles)
{
   unsigned int next_cycle = nb_cycles;
   unsigned int index = 0;
   unsigned int elapsed_time_psg = component_elapsed_time_[index++];
   unsigned int elapsed_time_z80 = component_elapsed_time_[index++];
   unsigned int elapsed_time_tape = 0;
   if constexpr (tape_present)
      elapsed_time_tape = component_elapsed_time_[index++];
   unsigned int elapsed_time_asic = component_elapsed_time_[index++];
   unsigned int elapsed_time_fdc = 0;
   if constexpr (fdc_present)
      elapsed_time_fdc = component_elapsed_time_[index++];

   unsigned int* elapsed = component_elapsed_time_;
   for (unsigned int i = 0; i < index; ++i)
   {
      if (*elapsed < next_cycle)
      {
         next_cycle = *elapsed;
      }
      ++elapsed;
   }

   running_ = true;
   while (next_cycle < nb_cycles)
   {
      if ( z80_.IsBreak())
      {
         
         run_ = false;
         z80_.AckBreak();
      }

      if (elapsed_time_psg == next_cycle)
      {
         elapsed_time_psg += psg_.Tick();
      }
      if constexpr (tape_present)
         RUN_COMPOSANT_N(tape_, elapsed_time_tape);

      // CRTC clock : end of the microsecond for the GATE ARRAY, then the next character (CRTC::Tick)
      if (elapsed_time_asic <= next_cycle)
         elapsed_time_asic += crtc_.Tick();


      if constexpr (fdc_present)
         RUN_COMPOSANT_N((fdc_), elapsed_time_fdc);

      if (elapsed_time_z80 <= next_cycle)
      {
         z80_.counter_++;
         elapsed_time_z80 += (z80_.*(z80_.tick_functions_)[z80_.machine_cycle_ | z80_.t_])();
      }
      if (expansion_reset_pending_)
         ApplyExpansionReset();
      if (tape_force_pending_)
      {
         if constexpr (tape_present)
            ApplyTapeForce(elapsed_time_tape, next_cycle);
         else
            tape_force_pending_ = false;
      }

      /*if (elapsed_time_dma <= next_cycle)
      {
         dma_[0].Tick();
         dma_[1].Tick();
         elapsed_time_dma += dma_[2].Tick();
      }*/

      if constexpr (components_present)
      {
         TickDevices(next_cycle);
         // Propagate SIG
         signals_.Propagate();
         ++next_cycle;
      }
      else
      {
         // The cycles until the next component tick are idle : their signals in one step (as in DebugNew)
         unsigned int next_event = nb_cycles;
         if (elapsed_time_z80 < next_event) next_event = elapsed_time_z80;
         if (elapsed_time_asic < next_event) next_event = elapsed_time_asic;
         if constexpr (tape_present)
            if (elapsed_time_tape < next_event) next_event = elapsed_time_tape;
         if constexpr (fdc_present)
            if (elapsed_time_fdc < next_event) next_event = elapsed_time_fdc;
         if (elapsed_time_psg > next_cycle && elapsed_time_psg < next_event) next_event = elapsed_time_psg;
         if (next_event > next_cycle + 1)
         {
            signals_.PropagateIdle(next_event - next_cycle);
            next_cycle = next_event;
         }
         else
         {
            signals_.Propagate();
            ++next_cycle;
         }
      }
   }
   running_ = false;
   index = 0;
   component_elapsed_time_[index++] = elapsed_time_psg - nb_cycles;
   component_elapsed_time_[index++] = elapsed_time_z80 - nb_cycles;
   if constexpr (tape_present) 
      component_elapsed_time_[index++] = elapsed_time_tape - nb_cycles;
   component_elapsed_time_[index++] = elapsed_time_asic - nb_cycles;
   if constexpr (fdc_present)
      component_elapsed_time_[index++] = elapsed_time_fdc - nb_cycles;

   if constexpr (components_present)
      RebaseDevices(nb_cycles);
}