#include "stdafx.h"
#include "Motherboard.h"

#include <algorithm>

Motherboard::Motherboard(SoundMixer* sound_mixer, IKeyboardHandler* keyboard_handler):
   step_in_(false),
   step_(false),
   keyboardhandler_(keyboard_handler),
   generic_breakpoint_(nullptr),
   supervisor_(nullptr), plus_(false),
   type_machine_(0), 
   address_bus_(16),
   data_bus_(8),
   memory_(&monitor_), 
   psg_(sound_mixer, keyboardhandler_),
   netlist_nmi_(&signals_.nmi_),
   play_city_(sound_mixer),
   cursor_line_(&expansion_port_),
   digiblaster_(sound_mixer)
{
   breakpoint_index_ = 0;
   memset(breakpoint_list_, 0, sizeof(breakpoint_list_));
   // SOUND of the expansion connector : into the amplifier
   expansion_port_.ConnectMixer(sound_mixer);
   // A printer ready on the printer connector by default
   printer_port_.Plug(&idle_printer_);
   // A joystick on COM1 by default ; the second one is plugged on demand (its switches type the keys of row 6)
   joystick_port_.Plug(&joysticks_[0], JoystickPort::kCom1);

   /*auto line_4mhz = gate_array.Get4MhzLine();
   auto line_1mhz = gate_array.Get1MhzLine();

   line_4mhz->AddComponent(&z80_);

   line_1mhz->AddComponent(&crtc_);*/
}

Motherboard::~Motherboard()
{

}

void Motherboard::InitMotherbard(ILog *log, IPlayback * sna_handler, IDisplay* display, IFdcNotify* notifier, IDirectories * directories, IConfiguration * configuration_manager)
{
   // Initialisation des donnes interne
   z80_.Init(&memory_, &signals_, log);

   signals_.address_bus_ = &address_bus_;
   signals_.data_bus_ = &data_bus_;
   signals_.ppi_ = &ppi_;
   signals_.fdc_ = &fdc_;
   signals_.crtc_ = &crtc_;
   signals_.vga_ = &vga_;
   signals_.z80_ = &z80_;
   signals_.memory_ = &memory_;
   signals_.asic_ = &asic_;

   // CRTC
   //crtc_.SetBus ( &address_bus_, &data_bus_ );
   crtc_.SetSig(&signals_);
   crtc_.SetGateArray(&vga_);
   crtc_.SetPPI(&ppi_);
   crtc_.SetPlayback(sna_handler);

   // Gate array
   monitor_.SetCRTC(&crtc_);
   monitor_.SetVGA(&vga_);
   monitor_.SetKeyboard(keyboardhandler_);
   monitor_.SetScreen(display);
   monitor_.SetPlayback(sna_handler);


   vga_.SetMonitor(&monitor_);
   vga_.SetDMA(dma_);

   dma_[0].Init(0, &memory_, &memory_, memory_.GetDMARegister(0), &psg_, &signals_);
   dma_[1].Init(1, &memory_, &memory_, memory_.GetDMARegister(1), &psg_, &signals_);
   dma_[2].Init(2, &memory_, &memory_, memory_.GetDMARegister(2), &psg_, &signals_);

   vga_.SetCRTC(&crtc_);
   vga_.SetBus(&address_bus_, &data_bus_);
   vga_.SetSig(&signals_);
   vga_.SetMemory(&memory_);
   //vga_.SetScreen ( Display_P );

   asic_.Init(&vga_, &crtc_, log);

   // Printer
   // Printer connector
   signals_.printer_port_ = &printer_port_;
   // Joystick connector : its common pins are driven by rows 9 and 6 of the keyboard matrix
   if (keyboardhandler_ != nullptr)
      keyboardhandler_->ConnectJoystickPort(&joystick_port_);


   // FDC ?

   fdc_.SetLog(log);
   fdc_.Init(&disk_type_manager_);
   fdc_.SetNotifier(notifier);
   tape_.SetLog(log);

   tape_.SetVGA(&vga_);
   crtc_.SetLog(log);

   // PPI et cfg standard
      // Type :
   typedef enum
   {
      ISP = 0x0,
      TRIUMPH = 0x2,
      SAIPHO = 0x4,
      SOLAVOX = 0x6,
      AWA = 0x8,
      SCHNEIDER = 0xA,
      ORION = 0xC,
      AMSTRAD = 0xE,
   } Amstrad_Type;

   ppi_.SetAmstradType(AMSTRAD);
   ppi_.SetPsg(&psg_);
   ppi_.SetSig(&signals_);
   ppi_.SetTape(&tape_);
   tape_.Init(directories, &ppi_, configuration_manager);

   psg_.SetDirectories(directories);
   psg_.SetLog(log);
   //keyboardhandler_.SetDirectories(directories);
//   keyboardhandler_.SetConfigurationManager(configuration_manager);
//   keyboardhandler_.LoadKeyboardMap("FRENCH");

   //UpdateComputer ();

   // Expansion

   crtc_.SetCursorLine(&cursor_line_);

   // Expansion connector
   expansion_port_.ConnectNmi(&netlist_nmi_);
   expansion_port_.ConnectReset([this] { expansion_reset_pending_ = true; });
   expansion_port_.ConnectMemory(&memory_);
   // LPEN -> LPSTB of the CRTC ; the light pen sees the beam of the monitor
   expansion_port_.ConnectLightPenStrobe(&crtc_);
   // AUX socket (Plus) : its LPEN pin is the same signal, its fire pins are in parallel with the first joystick
   aux_port_.ConnectLightPenStrobe(&crtc_);
   joystick_port_.ConnectAux(&aux_port_);
   if (!light_sensors_added_)
   {
      monitor_.AddLightSensor(&light_pen_);
      monitor_.AddLightSensor(&magnum_phaser_);
      monitor_.AddLightSensor(&west_phaser_);
      monitor_.AddLightSensor(&gunstick_);
      monitor_.AddLightSensor(&trojan_phazer_);
      light_sensors_added_ = true;
   }
   signals_.expansion_port_ = &expansion_port_;

   if (plus_)
   {
      InitStartOptimizedPlus();
   }
   else
   {
      InitStartOptimized();
   }
}

void Motherboard::OnOff()
{
   expansion_reset_pending_ = false;
   asic_.HardReset();

   memory_.Initialisation();
   // The monitor powers the computer: it restarts with it, its sweep in a known state.
   // A reset does not touch it.
   monitor_.Reset();
   vga_.PowerOn();
   crtc_.AbandonCharacterEdge();
   // The cards of the expansion connector are powered by the CPC
   expansion_port_.PowerOn();
   ResetChips();
}

void Motherboard::Reset()
{
   asic_.HardReset();

   memory_.ResetMapping();
   ResetChips();
}

void Motherboard::ResetChips()
{
   memory_.SetRmr2(0);

   psg_.Reset();
   signals_.Reset();

   // /RESET of the expansion connector
   expansion_port_.Reset();
}

void Motherboard::SetPlus(bool plus)
{
   plus_ = plus;
   aux_port_.SetPresent(plus_);

   // Set component to "plus"
   signals_.SetPlus(plus_);
   ppi_.SetPlus(plus_);
   vga_.SetPlus(plus_);
   memory_.SetPlus(plus_);
   // The monitor of the CPC+ is set for its image : the ASIC sends the HSYNC 1 us later than a
   // CRTC 0, 1, 2 with its GATE ARRAY (14.7.2), which would move the image 16 pixels to the left
   monitor_.SetHorizontalPosition(plus_ ? 16 : 0);
}


void Motherboard::InitStartOptimized()
{
   // Set the components call file
   // Get from settings, all components
   // Place them in the file
   memset(component_elapsed_time_, 0, sizeof(component_elapsed_time_));
   nb_components_ = 0;

   // PSG
   component_elapsed_time_[nb_components_] = 15;
   component_list_[nb_components_] = &psg_;
   component_list_[nb_components_]->this_tick_time_ = 15;
   nb_components_++;

   // CPU : Z80
   z80_index_ = nb_components_;
   component_elapsed_time_[nb_components_] = 0;
   component_list_[nb_components_] = &z80_;
   component_list_[nb_components_]->this_tick_time_ = 0;
   component_list_[nb_components_]->elapsed_time_ = component_list_[nb_components_]->this_tick_time_;
   nb_components_++;
   
   // Tape ?
   component_elapsed_time_[nb_components_] = 1;
   component_list_[nb_components_] = &tape_;
   component_list_[nb_components_]->this_tick_time_ = 1;
   nb_components_++;
   
   // CRTC : its next tick starts a microsecond, no character edge of the previous one is still to come
   component_elapsed_time_[nb_components_] = 11;
   component_list_[nb_components_] = &crtc_;
   component_list_[nb_components_]->this_tick_time_ = 11;
   crtc_.edge_pending_ = 0;
   nb_components_++;

   // FDC ?
   component_elapsed_time_[nb_components_] = 8;
   component_list_[nb_components_] = &fdc_;
   component_list_[nb_components_]->this_tick_time_ = 8;

   // SET sur 6128 ou si DDI ( dependant de la pr�senc du FDC, donc ?)
   ppi_.SetExpSignal(true);

   nb_components_++;

   for (int j = 0; j < nb_components_; j++)
   {
      if (component_list_[j] != NULL)
      {
         component_list_[j]->SetTickForcer(this);
      }
   }
}

void Motherboard::InitStartOptimizedPlus()
{
   // Set the components call file
   // Get from settings, all components
   // Place them in the file
   memset(component_elapsed_time_, 0, sizeof(component_elapsed_time_));
   nb_components_ = 0;

   // PSG
   component_elapsed_time_[nb_components_] = 15;
   component_list_[nb_components_] = &psg_;
   component_list_[nb_components_]->this_tick_time_ = 15;
   nb_components_++;

   // CPU : Z80
   z80_index_ = nb_components_;
   component_elapsed_time_[nb_components_] = 0;
   component_list_[nb_components_] = &z80_;
   component_list_[nb_components_]->this_tick_time_ = 0;
   component_list_[nb_components_]->elapsed_time_ = component_list_[nb_components_]->this_tick_time_;
   nb_components_++;

   // Tape ?
   component_elapsed_time_[nb_components_] = 1;
   component_list_[nb_components_] = &tape_;
   component_list_[nb_components_]->this_tick_time_ = 1;
   nb_components_++;

   // ASIC (CRTC clock)
   component_elapsed_time_[nb_components_] = 11;
   component_list_[nb_components_] = &asic_;
   component_list_[nb_components_]->this_tick_time_ = 11;
   crtc_.edge_pending_ = 0;
   nb_components_++;

   // FDC ? After the ASIC, in the order the run loops read the deadlines
   component_elapsed_time_[nb_components_] = 8;
   component_list_[nb_components_] = &fdc_;
   component_list_[nb_components_]->this_tick_time_ = 8;
   nb_components_++;

   // SET sur 6128 ou si DDI ( dependant de la pr�senc du FDC, donc ?)
   ppi_.SetExpSignal(true);

   for (int j = 0; j < nb_components_; j++)
   {
      if (component_list_[j] != NULL)
      {
         component_list_[j]->SetTickForcer(this);
      }
   }

   //
   // Create dynamic function :
   // - https://blogs.oracle.com/nike/entry/simple_jit_compiler_for_your
   // 1- Compute how many cycle we want to do in a single loop :
   //     - It has to be a multiple of the PPCM of the whole components - call this X time
   // 2 - Create the code
   /*if (generated_loop_.y != NULL)
   {
      VirtualFreeEx(GetCurrentProcess(), generated_loop_.y, 0, MEM_RELEASE);
   }

   byte* buf = (byte*)VirtualAllocEx(GetCurrentProcess(), 0, 1 << 16, MEM_COMMIT, PAGE_EXECUTE_READWRITE);

   if (buf == 0) return;

   byte* p = buf;


   *p++ = 0xC3; // ret


   generated_loop_.y = buf;*/
}

void Motherboard::Resync()
{
   // Set the components call file
   // Get from settings, all components
   // Place them in the file

   // PSG
   SetTickPeriod(&psg_, 0);

   // z80
   SetTickPeriod(&z80_, 0);

   // CRTC/Asic
   if (plus_)
   {
      SetTickPeriod(&asic_, 11);

      SetTickPeriod(&dma_[0], 11);
      SetTickPeriod(&dma_[1], 11);
      SetTickPeriod(&dma_[2], 11);
   }
   else
   {
      SetTickPeriod(&crtc_, 8);

   }

   // Tape ?
   SetTickPeriod(&tape_, 1);

   // FDC ?
   SetTickPeriod(&fdc_, 8);

   // Gate Array
   SetTickPeriod(&vga_, 2);

}

void Motherboard::ForceTick(IComponent* component, int ticks)
{
   // A component asks to be ticked earlier, in `ticks` cycles (0 : as soon as possible).
   // Its Tick() takes this_tick_time_ as the time elapsed since its previous tick: the
   // period that ends now has to keep the time already elapsed, or the component loses it.
   if (running_ && component == &tape_)
   {
      // The run loops keep the deadlines in local copies : they apply it themselves, after
      // the Z80 cycle that asked for it (an OUT to the PPI port C).
      tape_force_pending_ = true;
      tape_force_ticks_ = ticks;
      return;
   }

   for (int i = 0; i < nb_components_; i++)
   {
      if (component_list_[i] == component)
      {
         ShortenTickPeriod(component_list_[i], component_elapsed_time_[i], 0, ticks);
         return;
      }
   }
}

void Motherboard::ShortenTickPeriod(IComponent* component, unsigned int& deadline, unsigned int now, int ticks)
{
   const unsigned int delay = (ticks > 0) ? ticks : 1;
   const unsigned int remaining = deadline - now;
   component->this_tick_time_ = component->this_tick_time_ - remaining + delay;
   deadline = now + delay;
}

void Motherboard::ApplyExpansionReset()
{
   expansion_reset_pending_ = false;
   Reset();
}

void Motherboard::ApplyTapeForce(unsigned int& deadline, unsigned int now)
{
   tape_force_pending_ = false;
   ShortenTickPeriod(&tape_, deadline, now, tape_force_ticks_);
}

void Motherboard::SetTickPeriod(IComponent* component, int ticks)
{
   // Restart the component's period, whatever was elapsed (used once a snapshot is loaded).
   for (int i = 0; i < nb_components_; i++)
   {
      if (component_list_[i] == component)
      {
         if (ticks == 0)
         {
            component_list_[i]->this_tick_time_ -= (component_elapsed_time_[i] - 1);
            component_elapsed_time_[i] = 1;
         }
         else
         {
            component_list_[i]->this_tick_time_ = ticks;
            component_elapsed_time_[i] = ticks;
         }
         return;
      }
   }
}

// New
int Motherboard::DebugOpcodes( unsigned int& nb_opcodes )
{
   unsigned int next_cycle;
   unsigned int index = 0;
   unsigned int elapsed_time_psg = next_cycle = component_elapsed_time_[index++];
   unsigned int elapsed_time_z80 = component_elapsed_time_[index++];
   unsigned int elapsed_time_tape = component_elapsed_time_[index++];
   unsigned int elapsed_time_crtc = component_elapsed_time_[index++];
   unsigned int elapsed_time_fdc = component_elapsed_time_[index++];

   unsigned int* elapsed = component_elapsed_time_;
   for (unsigned int i = 0; i < index; ++i)
   {
      if (*elapsed < next_cycle)
      {
         next_cycle = *elapsed;
      }
      ++elapsed;
   }

   run_ = true;

   next_cycle = 0;

   int old_counter = next_cycle;
   const bool fdc_present = signals_.fdc_present_;
   running_ = true;
   while (run_ && nb_opcodes > 0)
   {
      if (elapsed_time_psg == next_cycle)
      {
         elapsed_time_psg += (psg_).Tick();
      }
      RUN_COMPOSANT_N(tape_, elapsed_time_tape);
      RUN_COMPOSANT_N(crtc_, elapsed_time_crtc);
      // No FDC (CPC 464 without DDI-1) : nothing decodes its ports, it is not clocked (as in StartOptimizedPlus)
      if (fdc_present)
         RUN_COMPOSANT_N(fdc_, elapsed_time_fdc);
      RUN_COMPOSANT_N(z80_, elapsed_time_z80);
      if (expansion_reset_pending_) ApplyExpansionReset();
      if (tape_force_pending_) ApplyTapeForce(elapsed_time_tape, next_cycle);

      if (HasClockedDevices())
         TickDevices(next_cycle);

      signals_.Propagate();
      ++next_cycle;

      /*if ((z80_.t_ == 1 &&
         (z80_.machine_cycle_ == Z80::M_M1_NMI
            || z80_.machine_cycle_ == Z80::M_M1_INT)
         )
         || (z80_.machine_cycle_ == Z80::M_FETCH
            && z80_.t_ == 4
            && ((z80_.current_opcode_ & 0xFF00) == 0)
            && elapsed_time_z80 == next_cycle
            )
         )*/
      if (z80_.new_instruction_)
      {
         counter_ += (component_elapsed_time_[z80_index_] - old_counter + 1);
         old_counter = component_elapsed_time_[z80_index_];
         {
            nb_opcodes--;
            if ( z80_.IsBreak())
            {
               run_ = false;
               z80_.AckBreak();
            }

            if (generic_breakpoint_)
            {
               run_ = generic_breakpoint_->IsBreak() ? false : true;
               memory_.ResetStockAddress();
            }
            for (unsigned int i = 0; i < breakpoint_index_; i++)
            {
               if (breakpoint_list_[i] == z80_.GetPC())
               {
                  // Break !
                  run_ = false;
               }
            }
         }
      }
   }

   running_ = false;
   index = 0;
   component_elapsed_time_[index++] = elapsed_time_psg - next_cycle;
   component_elapsed_time_[index++] = elapsed_time_z80 - next_cycle;
   component_elapsed_time_[index++] = elapsed_time_tape - next_cycle;
   component_elapsed_time_[index++] = elapsed_time_crtc - next_cycle;
   component_elapsed_time_[index++] = (fdc_present || elapsed_time_fdc > next_cycle) ? elapsed_time_fdc - next_cycle : 0;
   RebaseDevices(next_cycle);

   if (run_ &&  step_)
   {
      remember_step_ = true;
   }

   if (supervisor_ != NULL)
   {
      if (!run_) supervisor_->EmulationStopped();
      if (counter_ >= 4000000)
      {
         //supervisor_->SetEfficience(GetSpeedPercent());
         supervisor_->RefreshRunningData();
         // Refresh ?
      }
   }
   return next_cycle;
}

int Motherboard::DebugNew(unsigned int nb_cycles)
{
   unsigned int next_cycle = nb_cycles;
   unsigned int index = 0;
   unsigned int elapsed_time_psg = component_elapsed_time_[index++];
   unsigned int elapsed_time_z80 = component_elapsed_time_[index++];
   unsigned int elapsed_time_tape = component_elapsed_time_[index++];
   unsigned int elapsed_time_crtc = component_elapsed_time_[index++];
   unsigned int elapsed_time_fdc = component_elapsed_time_[index++];

   unsigned int* elapsed = component_elapsed_time_;
   for (unsigned int i = 0; i < index; ++i)
   {
      if (*elapsed < next_cycle)
      {
         next_cycle = *elapsed;
      }
      ++elapsed;
   }

   // Verifier que c'est un call, sinon, comme stepin
   if (step_)
   {
      // Compute next PC to stop
      if (z80_.IsCallInstruction(z80_.GetPC()))
      {
         stop_pc_ = z80_.GetPC() + z80_.GetOpcodeSize(z80_.GetPC());
      }
      else
      {
         if (!remember_step_)
         {
            // Step in !
            step_ = false;
            step_in_ = true;
         }
      }
   }
   run_ = true;

   next_cycle = 0;

   int old_counter = next_cycle;
   const bool fdc_present = signals_.fdc_present_;

   running_ = true;
   while (run_ && next_cycle < nb_cycles)
   {
      if (elapsed_time_psg == next_cycle)
      {
         elapsed_time_psg += (psg_).Tick();
      }
      RUN_COMPOSANT_N(tape_, elapsed_time_tape);
      RUN_COMPOSANT_N(crtc_, elapsed_time_crtc);
      // No FDC (CPC 464 without DDI-1) : nothing decodes its ports, it is not clocked (as in StartOptimizedPlus)
      if (fdc_present)
         RUN_COMPOSANT_N(fdc_, elapsed_time_fdc);
      RUN_COMPOSANT_N(z80_, elapsed_time_z80);
      if (expansion_reset_pending_) ApplyExpansionReset();
      if (tape_force_pending_) ApplyTapeForce(elapsed_time_tape, next_cycle);

      const bool clocked_devices = HasClockedDevices();
      if (clocked_devices)
         TickDevices(next_cycle);

      // The cycles until the next component tick are idle : the signals of all of them in one step, and the
      // instruction boundary below tested once, on the last one (the Z80 does not change in between). Not during
      // the first T-state of an interrupt acknowledge : the test is true on each of these cycles.
      unsigned int next_event = nb_cycles;
      if (elapsed_time_tape < next_event) next_event = elapsed_time_tape;
      if (elapsed_time_crtc < next_event) next_event = elapsed_time_crtc;
      if (elapsed_time_z80 < next_event) next_event = elapsed_time_z80;
      if (fdc_present && elapsed_time_fdc < next_event) next_event = elapsed_time_fdc;
      if (elapsed_time_psg > next_cycle && elapsed_time_psg < next_event) next_event = elapsed_time_psg;
      if (next_event > next_cycle + 1 && !clocked_devices
         && !(z80_.t_ == 1 && (z80_.machine_cycle_ == Z80::M_M1_NMI || z80_.machine_cycle_ == Z80::M_M1_INT)))
      {
         signals_.PropagateIdle(next_event - next_cycle);
         next_cycle = next_event;
      }
      else
      {
         signals_.Propagate();
         ++next_cycle;
      }

      if (  (  z80_.t_ == 1 &&
               (z80_.machine_cycle_ == Z80::M_M1_NMI
               || z80_.machine_cycle_ == Z80::M_M1_INT)
             )
          || (  z80_.machine_cycle_ == Z80::M_FETCH 
             && z80_.t_ == 4 
             && ((z80_.current_opcode_ & 0xFF00) == 0) 
             && elapsed_time_z80 == next_cycle
             )
         )
      {
         counter_ += (component_elapsed_time_[z80_index_] - old_counter + 1);
         old_counter = component_elapsed_time_[z80_index_];
         {
            if ( z80_.IsBreak())
            {
               run_ = false;
               z80_.AckBreak();
            }
            if (generic_breakpoint_)
            {
               run_ = generic_breakpoint_->IsBreak() ? false : true;
               memory_.ResetStockAddress();
            }
            for (unsigned int i = 0; i < breakpoint_index_; i++)
            {
               if (breakpoint_list_[i] == z80_.GetPC())
               {
                  // Break !
                  run_ = false;
               }
            }
            if (step_)
            {
               if (z80_.GetPC() == stop_pc_)
               {
                  step_ = false;
                  run_ = false;
                  remember_step_ = false;
               }
            }
            if (step_in_)
            {
               step_in_ = false;
               run_ = false;
            }
         }
      }
   }
   
   running_ = false;
   index = 0;
   component_elapsed_time_[index++] = elapsed_time_psg - next_cycle;
   component_elapsed_time_[index++] = elapsed_time_z80 - next_cycle;
   component_elapsed_time_[index++] = elapsed_time_tape - next_cycle;
   component_elapsed_time_[index++] = elapsed_time_crtc - next_cycle;
   component_elapsed_time_[index++] = (fdc_present || elapsed_time_fdc > next_cycle) ? elapsed_time_fdc - next_cycle : 0;
   RebaseDevices(next_cycle);

   if (run_ &&  step_)
   {
      remember_step_ = true;
   }

   if (supervisor_ != NULL)
   {
      if (!run_) supervisor_->EmulationStopped();
      if (counter_ >= 4000000)
      {
         //supervisor_->SetEfficience(GetSpeedPercent());
         supervisor_->RefreshRunningData();
         // Refresh ?
      }
   }
   return next_cycle;
}

void Motherboard::CleanBreakpoints()
{
   breakpoint_index_ = 0;
}

void Motherboard::AddBreakpoint(unsigned short addr)
{

   // Add breakpoint to list
   if (breakpoint_index_ < NB_BP_MAX)
   {
      breakpoint_list_[breakpoint_index_++] = addr;
   }
}

void Motherboard::ChangeBreakpoint(unsigned short  oldBP, unsigned short newBP)
{
   for (unsigned int i = 0; i < breakpoint_index_; i++)
   {
      if (breakpoint_list_[i] == oldBP)
      {
         breakpoint_list_[i] = newBP;
         return;
      }
   }
}

void Motherboard::RemoveBreakpoint(unsigned short addr)
{
   for (unsigned int i = 0; i < breakpoint_index_; i++)
   {
      if (breakpoint_list_[i] == addr)
      {
         breakpoint_list_[i] = 0;
         for (unsigned int j = i; j < breakpoint_index_ - 1; j++)
         {
            breakpoint_list_[j] = breakpoint_list_[j + 1];
         }
         breakpoint_index_--;
         return;
      }
   }
}

bool Motherboard::AddDefinedDevice(std::unique_ptr<IExpansionDevice> device, std::string& error)
{
   if (device == nullptr)
   {
      error = "no device";
      return false;
   }
   if (FindDevice(device->Id()) != nullptr)
   {
      error = std::string("the id \"") + device->Id() + "\" is already the one of a device";
      return false;
   }
   defined_devices_.push_back(std::move(device));
   return true;
}

std::vector<IDevice*> Motherboard::AllDevices()
{
   std::vector<IDevice*> devices;
   auto add = [&devices](IDevice* device)
   {
      if (std::find(devices.begin(), devices.end(), device) == devices.end()) devices.push_back(device);
   };
   for (IExpansionDevice* device : ExpansionCatalog()) add(device);
   for (IPrinterDevice* device : PrinterCatalog()) add(device);
   for (int common = 0; common < 2; common++)
      for (IJoystickDevice* device : JoystickCatalog(common)) add(device);
   for (IAuxDevice* device : AuxCatalog()) add(device);
   return devices;
}

std::vector<IDevice*> Motherboard::FindDevices(const std::string& id)
{
   std::vector<IDevice*> found;
   for (IDevice* device : AllDevices())
      if (id == device->Id()) found.push_back(device);
   return found;
}

IExpansionDevice* Motherboard::FindExpansionDevice(const std::string& id)
{
   for (IExpansionDevice* device : ExpansionCatalog())
      if (id == device->Id()) return device;
   return nullptr;
}

IPrinterDevice* Motherboard::FindPrinterDevice(const std::string& id)
{
   for (IPrinterDevice* device : PrinterCatalog())
      if (id == device->Id()) return device;
   return nullptr;
}

IJoystickDevice* Motherboard::FindJoystickDevice(const std::string& id, int common)
{
   if (common < 0 || common > 1) return nullptr;
   for (IJoystickDevice* device : JoystickCatalog(common))
      if (id == device->Id()) return device;
   return nullptr;
}

std::vector<std::string> Motherboard::GetExpansionChain() const
{
   std::vector<std::string> ids;
   for (int i = 0; i < expansion_port_.NbDevices(); i++)
      ids.push_back(expansion_port_.Device(i)->Id());
   return ids;
}

std::string Motherboard::GetPrinterDeviceId() const
{
   return (printer_port_.Device() != nullptr) ? printer_port_.Device()->Id() : std::string();
}

std::string Motherboard::GetJoystickDeviceId(int common) const
{
   const IJoystickDevice* device = joystick_port_.Device(common);
   return (device != nullptr) ? device->Id() : std::string();
}

bool Motherboard::SetExpansionChain(const std::vector<std::string>& ids)
{
   // The devices the chain will hold, in order
   std::vector<IExpansionDevice*> chain;
   bool all_known = true;
   for (const std::string& id : ids)
   {
      IExpansionDevice* device = FindExpansionDevice(id);
      if (device == nullptr || std::find(chain.begin(), chain.end(), device) != chain.end())
      {
         all_known = all_known && (device != nullptr);
         continue;
      }
      chain.push_back(device);
   }

   bool same = (static_cast<int>(chain.size()) == expansion_port_.NbDevices());
   for (size_t i = 0; same && i < chain.size(); i++)
      same = (expansion_port_.Device(static_cast<int>(i)) == chain[i]);
   if (same)
      return all_known;

   while (expansion_port_.NbDevices() > 0)
      expansion_port_.Unplug(expansion_port_.Device(expansion_port_.NbDevices() - 1));
   for (IExpansionDevice* device : chain)
      expansion_port_.Plug(device);
   return all_known;
}

bool Motherboard::SetPrinterDevice(const std::string& id)
{
   IPrinterDevice* device = id.empty() ? nullptr : FindPrinterDevice(id);
   if (printer_port_.Device() == device)
      return id.empty() || device != nullptr;
   printer_port_.Unplug();
   if (device != nullptr)
      printer_port_.Plug(device);
   return id.empty() || device != nullptr;
}

bool Motherboard::SetAuxDevice(const std::string& id)
{
   IAuxDevice* device = id.empty() ? nullptr : FindAuxDevice(id);
   if (!id.empty() && (device == nullptr || !plus_))
      return false;
   if (aux_port_.Device() == device)
      return true;
   aux_port_.Unplug();
   if (device != nullptr)
      aux_port_.Plug(device);
   return true;
}

bool Motherboard::SetJoystickDevice(int common, const std::string& id)
{
   if (common < 0 || common > 1) return false;
   IJoystickDevice* device = id.empty() ? nullptr : FindJoystickDevice(id, common);
   if (joystick_port_.Device(common) == device)
      return id.empty() || device != nullptr;
   joystick_port_.Unplug(common);
   if (device != nullptr)
      joystick_port_.Plug(device, common);
   return id.empty() || device != nullptr;
}
