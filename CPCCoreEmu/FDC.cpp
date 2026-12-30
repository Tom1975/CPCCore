#include "stdafx.h"
#include "FDC.h"

//#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <vector>
#include <cmath>

// Parameter definition for FDC commands

// NOT READY
#define NR 0x8


#define LOGFDC
//#define LOG_SENSE_INT
//#define LOG_EXEC
//#define LOG_MAX

#ifdef LOGFDC
#define LOG(str) \
   if (log_) {log_->WriteLog (str);}
#define LOGEOL if (log_) {log_->EndOfLine ();}
#define LOGB(str) \
   if (log_) {log_->WriteLogByte (str);}
#else
#define LOG(str) ;
#define LOGB(str) ;
#define LOGEOL ;
#endif

#define FDC_OUT_BUFFER_SIZE    1

#define SYNC_SIZE 0

#define MOVE_ONE_TRACK_LENGTH    512

#define SYNC_COUNT (12*8)

#define DELAY_INSTR 30
// Service timer of an offered data byte, in ticks of 2 us (one MFM cell). The next byte is assembled 16 cells after it :
// if the CPU has not read the offered one, the next is dropped (ReadSectorTick, R_READ_DATA). OR is latched one cell
// later, on the 17th, if the byte is still not read (34 us). The datasheet asks for a read within 13 us at 8 MHz (26 us
// on the CPC, 64nops) : the time that is safe, not the one of the OR flag.
// PROVISIONAL (RealCpc README, P49) : 17 is the only value that gives the FDCTEMPS measures of a real 6128 (a CPU loop
// reading a byte every 33 / 34 us : bytes dropped, DE + DD ; every 35 to 64 us : OR) ; 16 gives OR at 33 us, 18 at 40 us.
#define kDataServiceTicks 17

////////////////////////////////////////////////////////////////////////////////////////
// Result type
////////////////////////////////////////////////////////////////////////////////////////
#define R_S0     0x001
#define R_S1     0x002
#define R_S2     0x004
#define R_S3     0x008
#define R_TR     0x010
#define R_HD     0x020
#define R_SZ     0x080
#define R_LS     0x100

////////////////////////////////////////////////////////////////////////////////////////
// MACRO helper
////////////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////////////

FDC::FDC(void) : load_progress_(-1)
{
   delayed_load_ = false;
   delayed_load_container_ = false;
   notifier_ = NULL;
   log_ = NULL;

   // Specify values are not changed by a reset ; AMSDOS sets SRT = A, HUT = 1, HLT = 1, ND = 1 at boot
   timer_phase_ = 0;
   start_delay_ = 0;
   head_loaded_ = false;
   hut_ = 1;
   hlt_ = 2;
   step_rate_ = 6;
   dma_disable_ = true;
   start_dio_ = false;
   start_dio_pending_ = false;
   data_service_ticks_ = 0;
   result_gap_ = 0;
   result_last_ = false;

   for (int i = 0; i < NB_COMMAND_MAX; i++)
   {
      fdc_command_ [i].func = NULL;
      fdc_command_ [i].param_number = 0;
   }

   fdc_command_ [0x0] = FillStructFDCCommand (  0, 1, READ, NULL,                  0,    0);
   fdc_command_ [0x2] = FillStructFDCCommand (  8, 7, READ ,&FDC::ReadTrack,      0,    0, READWRITE );
   fdc_command_ [0x3] = FillStructFDCCommand (  2, 0, NONE ,&FDC::SpecifySpdDma,  0,    0 );
   fdc_command_ [0x4] = FillStructFDCCommand (  1, 1, NONE ,&FDC::SenseDriveState,0,    0 );
   fdc_command_ [0x5] = FillStructFDCCommand (  8, 7, WRITE,&FDC::WriteSector,    0,    0, READWRITE );
   fdc_command_ [0x6] = FillStructFDCCommand (  8, 7, READ ,&FDC::ReadSector,     0,    0, READWRITE );
   fdc_command_ [0x7] = FillStructFDCCommand (  1, 0, NONE ,&FDC::Recalib,        0,    0, RECAL );
   fdc_command_ [0x8] = FillStructFDCCommand (  0, 2, NONE ,&FDC::SenseIntState,  0,    0, SENSEINTSTATE );
   fdc_command_ [0x9] = FillStructFDCCommand (  8, 7, WRITE,&FDC::WrDeletedSec,   0,    0, READWRITE );
   fdc_command_ [0xA] = FillStructFDCCommand (  1, 7, NONE ,&FDC::ReadId,         0,    0, READWRITE );
   fdc_command_ [0xC] = FillStructFDCCommand (  8, 7, READ,&FDC::RdDeletedSec,    0,    0, READWRITE );
   fdc_command_ [0xD] = FillStructFDCCommand (  5, 7, WRITE,&FDC::FormatTrack,    0,    0, READWRITE );
   fdc_command_ [0xF] = FillStructFDCCommand (  2, 0, NONE ,&FDC::SeekTrackN,     0,    0, SEEK);
   fdc_command_ [0x11] = FillStructFDCCommand ( 8, 7, WRITE,&FDC::ScanEqual,      0,    0, READWRITE );
   fdc_command_ [0x19] = FillStructFDCCommand ( 8, 7, WRITE,&FDC::ScanLowOrEqual, 0,    0, READWRITE );
   fdc_command_ [0x1D] = FillStructFDCCommand ( 8, 7, WRITE,&FDC::ScanHighOrEqual,0,    0, READWRITE );

   for (int i = 0; i < NB_DRIVES; i++)
   {
      //disk_[i].Init ();
      disk_[i].Eject ();
   }

   current_drive_ = 0;
   Reset ();
}
void FDC::Init (DskTypeManager * disk_type_manager)
{
   for (int i = 0; i < NB_DRIVES; i++)
   {
      disk_[i].Init (disk_type_manager);
   }
}

void FDC::SetLog(ILog* log)
{
   log_ = log;
   for (int i = 0; i < NB_DRIVES; i++)
   {
      disk_[i].SetLog(log);
   }
}


void FDC::Reset ()
{
   delay_for_instruction_ = 0;
   rqm_ = true;
   dio_ = false;
   exm_ = false;
   cb_ = false;

   data_register_ = 0;
   state_ = INSTRUCTION;
   nb_data_in_buffer_ = 0;
   instruction_ = 0;
   busy_ = 0;

   ResetStatus();

   hu_ = 0;
   tr_ = 0;
   hd_ = 0;


   sc_ = 0;

   for (int i =0; i < NB_DRIVES; i++)
      sc_array_[i] = 0;

   sz_ = 0;
   ls_ = 0;
   gp_ = 0;
   sl_ = 0;
   fb_ = 0;

   time_for_bad_instruction_ = 0;

   current_command_ = C_NONE;

   // uPD765 microcode, 000 to 010 : drive states and present cylinders cleared, idle timer count at 0
   memset (drive_state_, 0, sizeof (drive_state_));
   memset (pcn_, 0, sizeof (pcn_));
   head_count_ = 0;
   head_load_count_ = 0;
   head_loaded_ = false;
   timer_event_ = false;
   selected_us_ = 0;
}


FDC::~FDC(void)
{
   for (int i = 0; i < NB_DRIVES; i++)
   {
      disk_[i].CleanDisk ();
   }
}

void FDC::SetMotor ( bool bOn)
{
   for (int i = 0; i < NB_DRIVES; i++)
   {
      disk_[i].StartMotor(bOn);
   }
}

void FDC::FlipDisk (unsigned int drive_number)
{
   disk_[drive_number].FlipDisk ();
}

void FDC::InsertBlankDisk ( unsigned int drive_number, IDisk::DiskType type)
{
   disk_[drive_number].InsertBlankDisk(type);
}

void FDC::EjectDisk (unsigned int drive_number )
{
   if ( disk_[drive_number].IsDiskPresent())
   {
      if (notifier_ != NULL) notifier_->DiskEject();
   }

   disk_[drive_number].Eject();
}

// 0 : Not present;  1 : No; 2 : Read; 3 : Write
int FDC::IsRunning (int drive )
{
   // Exist ?
   if ( !disk_[drive].IsDiskPresent ())
      return 0;

   if (state_ != INSTRUCTION && current_drive_ == drive )
   {
      if (current_command_ == C_WRITE_SECTOR
         ||current_command_ == C_FORMAT_TRACK)
      {
         return 3;
      }
      else
      {
         return 2;
      }
   }


   return 1;
}



void FDC::Out (unsigned short addr, unsigned char data)
{
   // 0xFA7E
   if ( (addr &0x0580) ==0x0000 )
   {
      bool motor_on = ((data & 0x01) == 0x01);
      if (motor_on^motor_on_)
      {
         if (log_)
         {
            if (motor_on)
            {
               LOG("Motor ON");
               LOGEOL
            }
            else
            {
               LOG("Motor OFF");
               LOGEOL
            }
         }
         motor_on_ = motor_on;
      }

      for (int i = 0; i < NB_DRIVES; i++)
      {
         disk_[i].StartMotor(motor_on);
      }
   }
   //if (Addr_P == 0xFB7F)
   else if (( (addr &0x0581) ==0x0101 )
      ||((addr & 0x0581) == 0x0100))
   {
      // Data register
      // Every command is taken, also while a drive is seeking (uPD765 microcode, 0B1) : the seek goes on afterwards
      if (state_ == INSTRUCTION)
      {
         current_command_ = C_NONE;   // set by the command, once its parameters are given
         delay_for_instruction_ = DELAY_INSTR;
         rqm_ = false;
         result_gap_ = 0;   // a command written before the end of the result gap takes over

         LOG ("Instruction : ");
         LOGB (data);
         LOG (" ");

         // Is this command valid ?
         if (fdc_command_ [data&0x1F].func == NULL)
         {
            // WTF ??
            results_count_ = 1;
            LOG ("FONCTION INCONNUE ! ");
            index_fdc_command_ = 0;
            results_[0] = 0x80;
            state_ = RESULT;

            LOGB (index_fdc_command_);
            LOGEOL;
            LOG ("Result : ");

            time_for_bad_instruction_ = 32;
            //m_DIO = true;
            //m_RQM = true;
            exm_ = false;
            cb_ = true;
         }
         else
         {

            // Set main register
            exm_ = false;
            dio_ = false;
            //m_RQM = true;
            cb_ = true;

            // Command ?
            // Parameters :
            mt_ = (data & 0x80)==0x80;
            mf_ = (data & 0x40)==0x40;
            sk_ = (data & 0x20)==0x20;

            data &= 0x1F;
            // The command code stays in the data register, without MT, MF, SK, which go to their own flags : a read of the
            // data register before the next byte gives it. PROVISIONAL (RealCpc README, P51) : FDCTEMPS, real 6128,
            // &42 written then the data register read 7 times : &02 each time.
            data_register_ = data;

            instruction_ = data;
            parameters_count_ = 0;

            index_fdc_command_ = data;

            if ( fdc_command_[index_fdc_command_].param_number > 0)
            {
               state_ = PARAMETER;
               LOG ("Param : ");
            }
            else
            {
               TimingBeforePhase ();
            }
         }
      }
      else if (state_ == PARAMETER)
      {
         LOGB ( data );
         delay_for_instruction_ = DELAY_INSTR;
         rqm_ = false;
         parameters_[parameters_count_++] = data;
         data_register_ = data;   // the parameter byte stays in the data register (P51)

         if (parameters_count_ == fdc_command_[index_fdc_command_].param_number )
         {
            delay_for_instruction_ = 0;
            // Nothing to do as now
            LOGEOL
               TimingBeforePhase ();

         }
      }

      // Everything undesrstood ?
      else if (state_ == EXEC)
      {
         if (fdc_command_[index_fdc_command_].transfer_type == WRITE)
         {
#ifdef LOG_EXEC
            LOGB ( data );
#endif
            // Exec phase
            data_buffer_[nb_data_in_buffer_++] = data;
            rqm_ = false;
            if (nb_data_offset_ == nb_data_in_buffer_)
            {
#ifdef LOG_EXEC
               LOGEOL
#endif
                  TimingAfterPhase ();
            }
         }
         else
            if (fdc_command_[index_fdc_command_].transfer_type == READ)
            {
               // ACQ the reading... (test 0x10 from fdctest)
               if (nb_data_in_buffer_>0)
                  nb_data_in_buffer_--;
            }

      }
      else if ( state_ == EXEC_PRECISE)
      {
         if (fdc_command_[index_fdc_command_].transfer_type == WRITE)
         {
            data_buffer_[nb_data_in_buffer_++] = data;
#ifdef LOG_EXEC
            LOGB(data);
#endif
            rqm_ = false;
         }
         else
         {
            if (nb_data_in_buffer_>0)
               nb_data_in_buffer_--;
#ifdef LOG_EXEC
            LOGB(data);
#endif
            rqm_ = false;
         }
      }
      else
      {
         LOG("Unknown state : m_State = ");
         LOGB(state_);
         LOG(" - Mainstatus = ");
         LOGB(main_status_);
         LOG (" Data = ");
         LOGB ( data );
         LOGEOL;

            // Set to result phase, with a '80' result
            exm_ = false;
         rqm_ = true;

         // Something to do ?
         results_count_ = 1;
         index_fdc_command_ = 0;
         results_[0] = 0x80;
         state_ = RESULT;
         LOGEOL
         LOG ("Result : ");
         dio_ = true;
      }
   }
}

unsigned char FDC::In ( unsigned short Addr_P )
{ 
   // %xxxxx0x1 0xxxxxx0
   //if (Addr_P == 0xFB7E )
   if ((Addr_P & 0x0581) == 0x0100)
   {
      // Build m_MainStatus:
      // todo : Use real values from diskgen

      //FDD3-0 Busy
      main_status_ =    busy_;
      // FDC Busy
      if (cb_) main_status_ |= 0x10;
      // EXecution Mode
      if (exm_) main_status_ |= 0x20;
      // Data Input/Output
      if (dio_) main_status_ |= 0x40;
      // ReQuest for Master
      if (rqm_) main_status_ |= 0x80;

      return main_status_;// |m_Busy;
   }
   //%xxxxx0x1 0xxxxxx1
   //else if (Addr_P == 0xFB7F )
   else if ((Addr_P & 0x0581) == 0x0101)
   {
      // Data register
      if (state_ == RESULT)
      {
         exm_ = false;
         if ( results_count_ > 0)
         {
            data_register_ = results_[fdc_command_ [index_fdc_command_].result_number - (results_count_--)];
            if (current_command_ != C_SENSE_INT_STATE)
            {
               LOGB(data_register_);
            }
         }
         // RQM falls on the read and comes back about 16 us later (FDC::Tick, result_gap_). Measured on a real CPC
         // (RealCpc README, FDC, 2026-11-18) : READ ID, the main status 5, 9, 13, 17, 21 us after each result byte :
         // 50 10 10 50 D0 (DIO down from about 8 us, back about 16 us, RQM about 18 us), after the last one
         // 50 10 90 80 80 (command phase with RQM from about 12 us, busy down about 16 us). The uPD765 datasheet and
         // 64nops give no time : PROVISIONAL, from this measure only.
         rqm_ = false;
         result_gap_ = 1;
         result_last_ = (results_count_ == 0);
         if ( results_count_ == 0)
         {
            if (current_command_ != C_SENSE_INT_STATE)
            {
               LOGEOL;
            }
            state_ = INSTRUCTION;
         }
      }
      else if ((state_ == EXEC) && (fdc_command_[index_fdc_command_].transfer_type == READ)
         &&  (current_command_ != C_READ_ID && current_command_ != C_READ_SECTOR) )
      {
         // Execute
         data_register_ = data_buffer_[nb_data_offset_++];
#ifdef LOG_EXEC
         if (current_command_ != C_SENSE_INT_STATE)
            LOGB ( data_register_ );
#endif

         // End of execution ?
         if (nb_data_offset_ == nb_data_in_buffer_)
         {
            results_count_ = fdc_command_ [index_fdc_command_].result_number;

#ifdef LOG_EXEC
            LOGEOL
#endif
               if ( dma_disable_)
                  exm_ = true;
               else
                  exm_ = false;
            // Go to result phase !
            TimingAfterPhase ();
         }
      }
      else if ( state_ == EXEC_PRECISE)
      {
         if (nb_data_in_buffer_ > FDC_OUT_BUFFER_SIZE)
         {
            // Wtf ?!
         }
         if (nb_data_in_buffer_ > 0)
         {
            data_register_ = data_buffer_[0];
            nb_data_in_buffer_--;
         }
#ifdef LOG_EXEC
         LOGB ( data_register_ );
#endif
         rqm_ = false;
      }
      // Otherwise (command phase, no command) : the data register is read as it is, with the last byte written or
      // offered (P51). Before, ST3 was given here (FDCTEMPS, real 6128 : &02 after the command byte &42, not ST3)

      return data_register_;
   }

   return 0; // ??

}

void FDC::TimingBeforePhase ()
{
   // Set timings
   /*m_Time = FdcCommand [m_IndexFDCCommand].TimingBefore ;
   if (m_Time == 0)*/
   {
      ExecPhase ();
   }
   /*   else
   {
   m_State = TimingBefore;
   }*/
}

namespace
{
   // Internal timer of the uPD765 : one event every 8192 periods of the 4 MHz clock of the CPC, 2.048 ms (1 ms at 8 MHz), in
   // FDC ticks of 2 us. It runs freely ; the microcode waits for its event (condition B0B) for the steps, the head load, the
   // head unload and the polling of the drives.
   const unsigned int kTimerPeriod = 1024;
   const unsigned int kLoadedStartDelay = 48;     // ~100 us (64nops : 90 to 100 NOPs)

   // Drive state, as the microcode keeps it for each of the four drives (R08 to R0B) : bits 7-4 count the timer events up to
   // the next step
   const unsigned char kDriveInterrupt = 0x01;    // an interrupt waits for SENSE INTERRUPT STATUS
   const unsigned char kDriveReady = 0x04;        // READY seen
   const unsigned char kDriveRecalibrate = 0x08;  // recalibrating ; still set at the end : track 0 not found (EC)

   // Bytes that go by unseen (uPD765 microcode) : after the index hole, 30 + 1 (39C, 3A0) ; after a sector, one byte after the
   // CRC, GPL bytes, three more (1FA, 2D2, 208)
   const unsigned int kIndexSkipBytes = 31;
   const unsigned int kSectorSkipBytes = 4;
   // One byte 00 is enough before the A1 of an ID (18D to 191). Daley Thompson's Olympic Challenge : after GPL (&2A), 6 of the
   // 12 bytes 00 are left before the next ID
   const int kIdSyncBits = 8;
   // The index hole is forgotten until this byte after the ID (280, 281)
   const unsigned int kDamSkipBytes = 26;
   // First cell after the ID where a byte 00 is seen. PROVISIONAL (RealCpc README, P44), between two bounds : FDCTOUT, track 27,
   // &C9 (real 6128) : the 00 that end on byte 28 (cell 448) are not seen ; Mike et Moko, track 37, &45 : they are seen before
   // the index hole, on cell 462
   const unsigned int kDamZeroCells = 456;
}

bool FDC::IsScan ()
{
   return current_command_ == C_SCAN_EQUAL || current_command_ == C_SCAN_LOW_OR_EQUAL || current_command_ == C_SCAN_HIGH_OR_EQUAL;
}

bool FDC::IsDataCommand ()
{
   return current_command_ == C_READ_ID || current_command_ == C_READ_SECTOR || current_command_ == C_READ_TRACK
      || current_command_ == C_WRITE_SECTOR || current_command_ == C_FORMAT_TRACK || IsScan ();
}

void FDC::StartExecution()
{
   if (state_ != EXEC && state_ != EXEC_PRECISE) return;
   if (!IsDataCommand ()) return;

   if (head_loaded_)
   {
      start_delay_ = kLoadedStartDelay;
      head_load_count_ = 0;
   }
   else
   {
      // Head load (microcode, 114 to 11A) : the second byte of SPECIFY without ND counts timer events (HLT x 2 ; 0 : 256).
      // An event that came during the command phase is still latched : with HLT = 1 the wait is 1.8 to 3.8 ms (64nops)
      start_delay_ = 0;
      head_load_count_ = (hlt_ == 0) ? 256 : hlt_;
   }
   head_loaded_ = true;
   head_count_ = 0;
   // Status #10 until the execution starts ; then the direction : FDC to CPU for the reads (Read ID too)
   start_dio_ = (current_command_ == C_READ_ID || current_command_ == C_READ_SECTOR || current_command_ == C_READ_TRACK);
   start_dio_pending_ = false;
   dio_ = false;
   exm_ = false;
}

// The execution starts : EXM, then DIO on the next tick
void FDC::BeginExecution ()
{
   exm_ = dma_disable_;
   start_dio_pending_ = start_dio_;
}

// Event of the internal timer : only the loops of the microcode that wait for it take it, otherwise it stays latched
void FDC::ServiceTimer ()
{
   if (!timer_event_) return;
   if (state_ == EXEC || state_ == EXEC_PRECISE)
   {
      if (head_load_count_ == 0) return;
      timer_event_ = false;
      if (--head_load_count_ == 0) BeginExecution ();
   }
   else if (state_ == RESULT)
   {
      // While the result bytes of a data command wait for the CPU, the head unload time runs (131)
      if (results_count_ == 0 || fdc_command_[index_fdc_command_].result_number != 7) return;
      timer_event_ = false;
      if (--head_count_ == 0) head_loaded_ = false;
   }
   else if (state_ == INSTRUCTION && !cb_)
   {
      // Idle loop (012) : the head unload time first ; the drives are served once it is over
      timer_event_ = false;
      if (head_count_ == 0) ServiceDrives ();
      else if (--head_count_ == 0) head_loaded_ = false;
   }
}

void FDC::TimingAfterPhase ()
{
   // The end of a data command is given by EndExecution
   if (IsDataCommand ()) return;

   //m_Time = FdcCommand [m_IndexFDCCommand].TimingAfter ;
   //if (m_Time == 0)
   {
      ResultPhase ();
   }
   /*else
   {
   m_State = TimingAfter;
   }*/
}

void FDC::ExecPhase ()
{
   results_count_ = fdc_command_ [index_fdc_command_].result_number;
   state_ = EXEC;

   if (current_command_ != C_SENSE_INT_STATE)
   {
      LOG("Exec : ");
   }

   nb_data_offset_ = nb_data_in_buffer_ = 0;
   if ( fdc_command_[index_fdc_command_].transfer_type == READ
      ||fdc_command_[index_fdc_command_].transfer_type == NONE)
   {
      if ( fdc_command_ [index_fdc_command_].func != NULL)
      {
         ((*this).*fdc_command_ [index_fdc_command_].func) ();
      }
      StartExecution();

      // Go to result phase !
      if (nb_data_offset_ == nb_data_in_buffer_)
      {
         TimingAfterPhase ();
      }
   }
   else
   {
      // Write
      if ( fdc_command_ [index_fdc_command_].func != NULL)
      {
         ((*this).*fdc_command_ [index_fdc_command_].func) ();
      }
      StartExecution();

   }
}

void FDC::ResultPhase ()
{
   exm_ = false;


   // Something to do ? Only when the result phase starts : a read (READ_END) is already in it, and its
   // results may already be read (the count is not given again)
   if (state_ != RESULT)
      results_count_ = fdc_command_ [index_fdc_command_].result_number;
   /*if (FdcCommand[m_IndexFDCCommand].TransferType == WRITE)
   {
   if ( FdcCommand [m_IndexFDCCommand].func != NULL)
   {
   ((*this).*FdcCommand [m_IndexFDCCommand].func) ();
   }
   }*/

   state_ = RESULT;
   if (current_command_ != C_SENSE_INT_STATE)
   {
      LOGEOL;
      LOG("Result : ");
   }
   if ( results_count_ == 0)
   {
      // Finish ? Reset the status to available;
      if (current_command_ != C_SENSE_INT_STATE)
      {
         LOGEOL
      }

      cb_ = false;
      exm_ = false;
      dio_ = false;
      //if (!m_bSeekEnd)
      rqm_ = true;

      state_ = INSTRUCTION;
   }
   else
   {
      dio_ = true;
      rqm_ = true;
   }
}


int FDC::LoadDisk ( unsigned int drive_number, const char* file_path, bool delayed)
{
   delayed_load_drive_ = drive_number;
   if ( disk_[delayed_load_drive_].IsDiskPresent())
   {
      // Disk present : Eject, then wait a bit...
      EjectDisk (delayed_load_drive_);
   }

   delayed_load_filepath_ = file_path;
   if (delayed)
   {
      // Set delayed load :
      delayed_load_container_ = false;

      delayed_load_ = true;
      delayed_load_count_ = 5000;
   }
   else
   {
      int ret = disk_[drive_number].LoadDisk (file_path);
      if (notifier_ != NULL) notifier_->ItemLoaded(file_path, ret, drive_number);
      return ret;
   }

   return 0;
}

int FDC::LoadDisk ( unsigned int drive_number, DataContainer* containter, bool delayed)
{
   delayed_load_drive_ = drive_number;
   if ( disk_[delayed_load_drive_].IsDiskPresent())
   {
      // Disk present : Eject, then wait a bit...
      EjectDisk (delayed_load_drive_);
   }
   delayed_load_filepath_ = containter->GetCurrentPath();
   if (delayed)
   {
      // Set differential load :
      delayed_load_container_ = true;

      std::vector<IDisk*> disk_list = disk_[drive_number].CreateDisk(containter, this, log_);
      // Load
      if (disk_list.size() == 0) return -1;
      disk_to_load_ = disk_list[0];

      delayed_load_ = true;
      delayed_load_count_ = 5000;
   }
   else
   {
      return disk_[drive_number].LoadDisk (containter);
   }

   return 0;
}

int FDC::LoadDiskDelayed ( )
{
   int ret =  (delayed_load_container_)?disk_[delayed_load_drive_].LoadDisk (disk_to_load_):disk_[delayed_load_drive_].LoadDisk (delayed_load_filepath_.c_str());
   delayed_load_ = false;
   load_progress_ = -1;
   return ret;
}

int FDC::CompareDriveAandB()
{
   return disk_[0].CompareToDisk ( &disk_[1] );
}


const char* FDC::GetDiskPath (unsigned int drive_number)
{
   // Disk path
   return disk_[drive_number].GetCurrentLoadedDisk ();
}

bool FDC::IsDiskPresent ( int drive )
{
   return disk_[drive].IsDiskPresent ();
}

void FDC::WriteDisk ( unsigned int drive_number)
{
   disk_[drive_number].WriteDisk ();
}

void FDC::WriteDiskAs( unsigned int drive_number, const char* file_path, const FormatType* format)
{
   disk_[drive_number].WriteDisk (file_path, format);
}

///////////////////////////////////////////
// Main ticker
unsigned int FDC::Tick( )
{
   // Delayed load ?
   if ( delayed_load_ )
   {
      --delayed_load_count_;
      if ( delayed_load_count_ == 0)
      {
         // Load the disk
         int ret = LoadDiskDelayed();

         // Notify the disk loaded
         if (notifier_ != NULL) notifier_->ItemLoaded( delayed_load_filepath_.c_str(), ret, delayed_load_drive_);
      }


   }

   /*if (m_bReady != disk_[current_drive_].IsDiskReady())
   {
   m_bReadyLineChanged = true;
   m_bReady = disk_[current_drive_].IsDiskReady();
   }*/


   // Compute the head.
   // Theory : If the motor is on, one impulse = 2 us
   // MFM type : One bit is 2 impulse
   // One byte is 16 impulse, so 32 us.
   // On track is run 300 time per second.
   // So : One track is DEFAULT_TRACK_SIZE byte max.

   // Here : Handle 1 MFM impulse

   for (int i = 0; i < NB_DRIVES; i++)
   {
      disk_[i].Tick ();
   }

   if (time_for_bad_instruction_ > 0)
   {
      --time_for_bad_instruction_;
      if (time_for_bad_instruction_ == 0)
      {
         dio_ = true;
         rqm_ = true;
      }
   }

   if (++timer_phase_ >= kTimerPeriod)
   {
      timer_phase_ = 0;
      timer_event_ = true;
   }

   // A data byte still not read one cell after the next one was dropped : overrun (kDataServiceTicks)
   if (data_service_ticks_ > 0 && --data_service_ticks_ == 0 && state_ == EXEC_PRECISE && nb_data_in_buffer_ > 0
      && fdc_command_[index_fdc_command_].transfer_type == READ)
   {
      or_ = true;
   }

   // Result byte read : RQM and DIO come back as measured (see FDC::In), one tick = 2 us
   if (result_gap_ > 0)
   {
      ++result_gap_;
      if (result_gap_ == 5)
      {
         dio_ = false;
      }
      if (!result_last_)
      {
         if (result_gap_ == 9) dio_ = true;
         if (result_gap_ == 10) { rqm_ = true; result_gap_ = 0; }
      }
      else
      {
         if (result_gap_ == 7) rqm_ = true;
         if (result_gap_ == 9)
         {
            cb_ = false;
            result_gap_ = 0;
         }
      }
   }

   if (delay_for_instruction_>0)
   {
      --delay_for_instruction_;
      if (delay_for_instruction_ == 0 ) rqm_ = true;
   }

   // Something to do ??
   if ((state_ == EXEC || state_ == EXEC_PRECISE) && IsDataCommand ())
   {
      if (head_load_count_ > 0)
      {
         // Head load : ServiceTimer starts the execution
      }
      else if (start_delay_ > 0)
      {
         if (--start_delay_ == 0) BeginExecution ();
      }
      else
      {
         if (start_dio_pending_)
         {
            start_dio_pending_ = false;
            dio_ = true;
         }
         if (current_command_ != C_FORMAT_TRACK && SearchStoppedByNotReady ())
         {
            // The command is over
         }
         else if (disk_[current_drive_].NewBitAvailable ())
         {
            if (current_command_ == C_FORMAT_TRACK) FormatTrackTick ();
            else DataCommandTick ();
         }
      }
   }

   ServiceTimer ();

   return this_tick_time_ = 8;
}


/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// COMMANDS
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////
// Drive and head of a command, its first parameter (uPD765 microcode, 138)
void FDC::SelectDrive ()
{
   hu_ = parameters_[0]&0x3; // Drive number. US1 is not connected on the CPC ( -> Sphaira) : 2 and 3 are the drives 0 and 1
   current_drive_ = hu_&0x1;
   head_select_ = (parameters_[0]&0x04)>>2;
   // Another drive than the last one selected : the head is unloaded
   if (hu_ != selected_us_) head_loaded_ = false;
   selected_us_ = hu_;
   disk_[current_drive_].SetSide (head_select_);
}

// Common start of the commands that read or write the disk (0EE to 107). Returns false if the command is already over
bool FDC::StartDataCommand (Commands command, bool write)
{
   current_command_ = command;
   nb_data_in_buffer_ = 0;
   rqm_ = false;
   ResetStatus ();
   SelectDrive ();
   disk_[current_drive_].SetMfm (mf_ ? DiskGen::CODE_MFM : DiskGen::CODE_FM);

   if (!disk_[current_drive_].IsDiskReady ())
   {
      // The interrupt waiting for this drive and the READY seen are forgotten, the head is unloaded (102 to 106)
      drive_state_[hu_] &= ~(kDriveInterrupt | kDriveReady);
      EndNotReady ();
      head_loaded_ = false;
      head_count_ = 0;
      return false;
   }
   drive_state_[hu_] = (drive_state_[hu_] & ~kDriveInterrupt) | kDriveReady;

   if (write && disk_[current_drive_].IsWriteProtected ())
   {
      nw_ = true;
      EndExecution (1);
      return false;
   }

   state_ = EXEC_PRECISE;
   current_command_phase_ = R_LOAD_HEAD;
   read_sector_state_ = 0;
   index_hole_encountered_ = 0;
   index_latch_ = false;
   on_index_ = false;
   id_mark_seen_ = false;
   search_st2_ = 0;
   sector_cm_ = false;
   return true;
}

// C, H, R, N, EOT, GPL, and DTL or STP
void FDC::TakeDataParameters ()
{
   tr_ = parameters_[1] ;
   hd_ = parameters_[2] ;
   sc_ = parameters_[3] ;
   sz_ = parameters_[4] ;
   ls_ = parameters_[5] ;
   gp_ = parameters_[6] ;
   sl_ = parameters_[7] ;
}

// Result phase of a data command : ST0 ST1 ST2 and C H R N, the registers of the FDC as they are
void FDC::EndExecution (unsigned char interrupt_code)
{
   interrupt_code_ = interrupt_code;
   HandleResult (R_S0|R_S1|R_S2|R_TR|R_HD|R_LS|R_SZ);
   start_delay_ = 0;
   head_load_count_ = 0;
   start_dio_pending_ = false;
   // Head unload time : HUT x 16 timer events, on 8 bits (2FF to 303). HUT = 0 : no count, the head stays loaded
   head_count_ = (unsigned char)(hut_ << 4);
   dio_ = true; exm_ = false; rqm_ = true;
   state_ = RESULT;
}

void FDC::EndNotReady ()
{
   not_ready_ = true;
   EndExecution (1);
}

// The search of an ID or of a data field hears the index hole and READY only while it waits for a byte 00 (18E, 19B)
bool FDC::IsSearching ()
{
   return current_command_phase_ == R_FIND_SYNC_FIELD
      || (current_command_phase_ == R_FIND_DAM && dam_syncs_ == 0 && !dam_zero_ && dam_bits_ >= kDamSkipBytes * 16);
}

bool FDC::SearchStoppedByNotReady ()
{
   if (!IsSearching () || disk_[current_drive_].IsDiskReady ()) return false;
   drive_state_[hu_] &= ~kDriveReady;
   EndNotReady ();
   return true;
}

// Index hole. Returns true if it ends the command
bool FDC::HandleIndexHole ()
{
   const bool on_index = disk_[current_drive_].IsHeadOnIndex ();
   if (on_index && !on_index_) index_latch_ = true;
   on_index_ = on_index;
   if (!index_latch_) return false;

   if (current_command_phase_ == R_FIND_INDEX_HOLE)
   {
      // READ TRACK starts here (399)
      InitHandleSkipBytes (kIndexSkipBytes);
      return false;
   }
   if (!IsSearching ()) return false;

   index_latch_ = false;
   if (++index_hole_encountered_ < 2)
   {
      // First time : the search of an ID starts again, a little after the hole (19D to 1A1, 39C). An ID that begins less than
      // 31 bytes after the hole is not seen
      read_sector_state_ = 0;
      InitHandleSkipBytes (kIndexSkipBytes);
      return false;
   }
   // Second time : ND if at least one ID address mark was seen since the start of the command, MA otherwise (1AD to 1B1).
   // WC and BC tell why the sector was not found
   if (id_mark_seen_) nd_ = true;
   else ma_ = true;
   status_2_ |= search_st2_;
   EndExecution (1);
   return true;
}

void FDC::InitHandleSkipBytes (unsigned int bytes)
{
   current_command_phase_ = R_SKIP_BYTES;
   data_to_read_ = bytes * 16;
}

// Cells that go by unseen ; true at the end
bool FDC::HandleSkipBytes ()
{
   disk_[current_drive_].GetCurrentBit ();
   return --data_to_read_ == 0;
}

// The sector is done : the next one (2CD to 2E8), or the end of the command
void FDC::NextSector ()
{
   if (sc_ == ls_)
   {
      if (!mt_ || (hd_ & 1) == 1)
      {
         if (IsScan ())
         {
            status_2_ |= 0x04;   // SN, a normal end (332)
            EndExecution (0);
         }
         else
         {
            en_ = true;          // There is no TC on the CPC : a read or a write always ends so
            EndExecution (1);
         }
         return;
      }
      // MT : from the first sector of the other head. ST0 gives this head
      head_select_ ^= 1;
      disk_[current_drive_].SetSide (head_select_);
      sc_ = (IsScan () && (sc_ & 1) == 0) ? sl_ : 1;
      hd_ ^= 1;
   }
   else
   {
      sc_ += IsScan () ? sl_ : 1;
   }
   sc_array_[current_drive_] = sc_;
   index_hole_encountered_ = 0;
   read_sector_state_ = 0;
   // GAP 3 : GPL bytes go by, 0 being 256
   InitHandleSkipBytes ((gp_ == 0 ? 256 : gp_) + kSectorSkipBytes);
}

// An ID is read, its CRC is not checked yet (263 to 270, 3A3 to 3B8)
void FDC::HandleId (const unsigned char* id)
{
   if (current_command_ == C_READ_ID)
   {
      tr_ = id[0];
      hd_ = id[1];
      sc_ = id[2];
      sz_ = id[3];
   }
   else if (current_command_ == C_READ_TRACK)
   {
      // Every sector is read, ND tells that an ID was not the one expected
      if (id[0] != tr_ || id[1] != hd_ || id[2] != sc_ || id[3] != sz_) nd_ = true;
   }
   else if (id[0] != tr_)
   {
      // WC or BC : the C of every ID that goes by is compared first, whatever its R (FDCTOUT, real 6128, track 18 : the
      // R = C1 not found gives BC, set by the ID C2 whose C is FF). C = FF gives BC only (29D to 2A1)
      search_st2_ |= (id[0] == 0xFF) ? 0x02 : 0x10;
      InitHandleSyncField ();
      return;
   }
   else if (id[1] != hd_ || id[2] != sc_ || id[3] != sz_)
   {
      InitHandleSyncField ();
      return;
   }
   InitHandleCRC ();
}

void FDC::HandleIdCrc (bool crc_ok)
{
   if (current_command_ == C_READ_ID)
   {
      if (crc_ok)
      {
         EndExecution (0);
         return;
      }
      // READ ID gives "the first correct ID" (uPD765 datasheet), it goes on to the next one (FDCTOUT, real 6128 : on the
      // track 15, whose first ID has a wrong CRC, READ ID always ends with ST0 = 0)
      de_ = false;
      InitHandleSyncField ();
      return;
   }
   if (current_command_ != C_READ_TRACK)
   {
      if (!crc_ok)
      {
         // CRC error in the ID of the sector : the command ends, DE, no data, nothing written (FDCTOUT, real 6128, track 15 :
         // &40 &20 &00 ; an ID with a wrong CRC that is not the one searched for is passed over)
         status_2_ |= search_st2_;
         EndExecution (1);
         return;
      }
      search_st2_ = 0;
      if (current_command_ == C_WRITE_SECTOR)
      {
         InitHandlePreDataWrite ();
         return;
      }
   }
   // SCAN : the first byte is asked for before the data field ; the one of a sector passed over is still there (27B)
   if (IsScan () && !sector_cm_) rqm_ = true;
   sector_cm_ = false;
   read_sector_state_ = 1; // DATA phase
   InitHandleDataMark ();
}

// The data mark is read (290 to 2B2)
void FDC::HandleMark (unsigned char mark)
{
   if (mark != (read_deleted_ ? 0xF8 : 0xFB))
   {
      status_2_ |= 0x40;      // CM
      sector_cm_ = true;
      if (sk_)
      {
         // Skip : the data field and its CRC go by, then the next sector
         InitHandleSkipBytes ((0x80 << (std::min<unsigned char>(sz_, (unsigned char)0x8))) + 2);
         current_command_phase_ = R_SKIP_DATA;
         return;
      }
   }
   data_to_return_ = DataBytesToTransfer ();
   scan_equal_ = true;
   scan_met_ = true;
   InitHandleReadData (0x80 << (std::min<unsigned char>(sz_, (unsigned char)0x8)));
}

// A byte of the data field is assembled
void FDC::HandleDataByte (unsigned char assembled, bool last)
{
   if (IsScan ())
   {
      crc_.AddByteToCrc (assembled);
      if (nb_data_in_buffer_ == 0)
      {
         or_ = true;
      }
      else
      {
         nb_data_in_buffer_--;
         // A byte #FF from the CPU is a "don't care" : it matches any byte of the sector (uPD765 datasheet ; acid fdctest,
         // "scan ... (cpu=ff, sector=pattern)" : ST2 = #08, scan hit, for the three scans). A byte #FF of the sector is
         // compared as data ("cpu=pattern, sector=ff" passes so).
         if (data_buffer_[0] != 0xFF)
         {
            if (assembled != data_buffer_[0]) scan_equal_ = false;
            if (!scan_func_ (assembled, data_buffer_[0])) scan_met_ = false;
         }
      }
      rqm_ = !last;
      return;
   }
   // Only the first data_to_return_ bytes go to the CPU (N = 0 : 80), the others are read for the CRC.
   // PROVISIONAL (RealCpc README, P49) : the sequencer of the uPD765 loads the data register and the CRC checker with the
   // assembled byte only when the previous one was read (DRQ / RQM down). A byte assembled while the previous one is still
   // waiting is dropped : not offered, not checked, but counted in the sector length, so the data CRC of the sector is then
   // wrong (DE + DD), without OR. OR comes from the service timer of the offered byte only (Tick, kDataServiceTicks).
   // FDCTEMPS, real 6128, CPU loop reading a byte every 33 or 34 us : 489 / 463 bytes, ST1 &20, ST2 &20 ; every 35 us or
   // more : OR, &10 &00.
   if (data_to_return_ == 0)
   {
      crc_.AddByteToCrc (assembled);
      return;
   }
   --data_to_return_;
   if (nb_data_in_buffer_ > 0) return;   // Dropped : the CPU has not read the byte before
   crc_.AddByteToCrc (assembled);
   data_buffer_[0] = assembled;
   nb_data_in_buffer_ = 1;
   data_service_ticks_ = kDataServiceTicks;
   rqm_ = true;
}

// The CRC of the data field is read, or the sector is written : end of the command or next sector (2C2 to 2EB, 328 to 335)
void FDC::EndOfSector ()
{
   if (IsScan ())
   {
      if (de_ || or_)
      {
         EndExecution (1);
      }
      else if (scan_met_)
      {
         // The first sector that meets the condition ends the SCAN ; SH if it is equal
         if (scan_equal_) status_2_ |= 0x08;
         EndExecution (0);
      }
      else if (sector_cm_)
      {
         status_2_ |= 0x04;
         EndExecution (0);
      }
      else
      {
         NextSector ();
      }
      return;
   }
   // READ TRACK goes on after a CRC error or a sector whose mark is not the one of the command, not after an overrun
   if (or_ || (de_ && current_command_ != C_READ_TRACK))
   {
      EndExecution (1);
   }
   else if (sector_cm_ && current_command_ == C_READ_SECTOR)
   {
      EndExecution (0);
   }
   else
   {
      NextSector ();
   }
}

// One cell of the disk for READ ID, READ (DELETED) DATA, READ TRACK, WRITE (DELETED) DATA and the SCANs : one program in the
// uPD765 (microcode extracted from the die, https://github.com/dbalsom/uPD765 ; the addresses in the comments are its own)
void FDC::DataCommandTick ()
{
   if (HandleIndexHole ()) return;

   unsigned char mark = 0;
   switch (current_command_phase_)
   {
   case R_LOAD_HEAD:
      if (HandleLoadHead () == 1)
      {
         if (current_command_ == C_READ_TRACK) InitHandleFindIndexHole ();
         else InitHandleSyncField ();
      }
      break;
   case R_SKIP_BYTES:
      if (HandleSkipBytes ())
      {
         index_latch_ = false;
         InitHandleSyncField ();
      }
      break;
   case R_FIND_SYNC_FIELD:
      if (HandleSyncField ()) InitHandleIDAM ();
      break;
   case R_FIND_IDAM:
   case R_FIND_ADRESS_MARK:
   case R_FIND_IDAM_FOUND:
   {
      const int found = HandleIDAM (&mark);
      if (found == 0) break;
      if (found == 1 && mark == 0xFE)
      {
         id_mark_seen_ = true;
         InitHandleCHRN ();
      }
      else
      {
         InitHandleSyncField ();
      }
      break;
   }
   case R_READ_CHRN:
      if (HandleCHRN (&results_[3]) == 2) HandleId (&results_[3]);
      break;
   case R_CHECK_CRC:
   {
      const int crc = HandleCRC (read_sector_state_ == 1);
      if (crc == 0) break;
      if (read_sector_state_ == 0) HandleIdCrc (crc == 1);
      else EndOfSector ();
      break;
   }
   case R_FIND_DAM:
      switch (HandleDataMark (&mark))
      {
      case 1:
         HandleMark (mark);
         break;
      case 3:
         // The first mark seen after the ID is not a data mark, or comes too late : MA, MD (FDCTOUT, real 6128)
         ma_ = true;
         status_2_ |= 0x01;
         EndExecution (1);
         break;
      default:
         break;
      }
      break;
   case R_SKIP_DATA:
      if (HandleSkipBytes ()) NextSector ();
      break;
   case R_READ_DATA:
   {
      unsigned char assembled = 0;
      const int read = HandleReadData (&assembled, false);
      if (read == 0) break;
      HandleDataByte (assembled, read == 2);
      if (read == 2) InitHandleCRC ();
      break;
   }
   case R_PRE_DATA_WRITE:
      // Sync data and data mark
      if (HandlePreDataWrite () == 1) InitHandleWriteData ();
      break;
   case R_WRITE_DATA:
   {
      const int written = HandleWriteData ();
      if (written == 2) InitHandleWriteCrc ();
      else if (written == 3) or_ = true;
      break;
   }
   case R_WRITE_CRC:
      if (HandleWriteCrc () == 1) EndOfSector ();
      break;
   default:
      break;
   }
}

///////////////////////////////////////////
// Read ID
void FDC::ReadId() // 4a
{
   StartDataCommand (C_READ_ID, false);
}

///////////////////////////////////////////
// cReadSector
void FDC::ReadSector ()   // 6
{
   read_deleted_ = false;
   TakeDataParameters ();
   sc_array_[parameters_[0] & 0x1] = sc_;
   StartDataCommand (C_READ_SECTOR, false);
}

///////////////////////////////////////////
// cReadTrack
void FDC::ReadTrack ()
{
   read_deleted_ = false;
   TakeDataParameters ();
   // R is not used : the sectors are counted from 1, up to EOT (uPD765 microcode, 398)
   if (StartDataCommand (C_READ_TRACK, false)) sc_ = 1;
}

///////////////////////////////////////////
// cSpecifySPDDMA
// The step timer counts events of 8192 periods of the 4 MHz clock of the CPC (a 13 bit prescaler : the 1 ms of the datasheet
// at 8 MHz is 2.048 ms here) : (16 - SRT) x 2.048 ms a step (FDCTEMPS, real 6128 : SRT C, A, 8, 6 give 8.19, 12.29, 16.39,
// 20.48 ms)
void FDC::SpecifySpdDma()
{
   // b 4..7 : steprate (16-n) timer events
   unsigned char n = parameters_[0] >> 4;
   step_rate_ = (16-n);
   hut_ = parameters_[0] & 0x0F;
   hlt_ = parameters_[1] & 0xFE;
   dma_disable_ = parameters_[1]&0x1;

   dma_disable_  = true;
}

///////////////////////////////////////////
// SEEK, RECALIBRATE and the polling of the drives (uPD765 microcode, 02E to 0B0 and 14F to 186)
//
// The FDC keeps for each of its four drives a state, the present cylinder (PCN) and the cylinder to reach (NCN). Between two
// commands, once the head unload time is over, every event of the internal timer serves the four drives : it steps the ones
// that seek, several at a time if asked, and watches READY on the others. A command stops this service until its end.

// The cylinder to reach shares its register with C (drive 0), H (drive 1), N (drive 2) and EOT (drive 3) of the data commands
unsigned char& FDC::TargetCylinder (unsigned int drive)
{
   switch (drive)
   {
   case 0: return tr_;
   case 1: return hd_;
   case 2: return sz_;
   default: return ls_;
   }
}

void FDC::StartSeek (bool recalibrate, unsigned char cylinder)
{
   SelectDrive ();
   rqm_ = false;
   current_command_ = C_NONE;

   unsigned char& state = drive_state_[hu_];
   state = recalibrate ? (0xF0 | kDriveRecalibrate) : 0xF0;   // the first step is for the next event of the timer
   if (recalibrate) pcn_[hu_] = 0;
   TargetCylinder (hu_) = cylinder;
   busy_ |= (1 << hu_);

   if (!disk_[current_drive_].IsDiskReady ())
   {
      state = (state & ~kDriveRecalibrate) | kDriveInterrupt;
   }
   else
   {
      state |= kDriveReady;
      if (pcn_[hu_] == cylinder)
      {
         state |= kDriveInterrupt;
         return;
      }
      if (notifier_ != NULL)
         notifier_->TrackChanged (recalibrate ? -disk_[current_drive_].GetCurrentTrack () : cylinder - pcn_[hu_]);
   }
   head_loaded_ = false;
   head_count_ = 0;
}

void FDC::Recalib () // 07
{
   // 77 steps at most
   StartSeek (true, 77);
}

void FDC::SeekTrackN()   // 0F
{
   // The FDC steps the head up to the cylinder asked for, whatever the disk holds (it only counts its step pulses). The drive
   // stops the head at its mechanical stop (DiskGen). (FDCTOUT : SEEK 33 on a 33 track disk)
   StartSeek (false, parameters_[1]);
}

void FDC::ServiceDrives ()
{
   for (unsigned int drive = 0; drive < 4; drive++)
   {
      unsigned char& state = drive_state_[drive];
      DiskGen& disk = disk_[drive & 1];
      const bool ready = disk.IsDiskReady ();
      if ((busy_ & (1 << drive)) == 0)
      {
         // No seek : a change of READY gives an interrupt
         if (ready != ((state & kDriveReady) != 0)) state = (state ^ kDriveReady) | kDriveInterrupt;
         continue;
      }
      if (state & kDriveInterrupt) continue;   // the seek is over, not sensed yet
      state += 0x10;
      if ((state & 0xF0) != 0) continue;       // step period (16 - SRT events)
      if (!ready)
      {
         // Not ready during the seek : it ends with NR (Basun : SEEK 38 from 39, motor just stopped)
         state = (state & ~kDriveReady) | kDriveInterrupt;
         continue;
      }
      int step;
      unsigned char& target = TargetCylinder (drive);
      if (state & kDriveRecalibrate)
      {
         if (disk.IsTr0 ())
         {
            state = (state & ~kDriveRecalibrate) | kDriveInterrupt;
            continue;
         }
         if (target-- == 0)
         {
            state |= kDriveInterrupt;          // EC
            continue;
         }
         step = -1;
      }
      else
      {
         if (pcn_[drive] == target)
         {
            // The period of the last step is over : seek end (FDCTEMPS, real 6128 : n x SRT, plus the time up to the first event)
            state |= kDriveInterrupt;
            continue;
         }
         step = (target > pcn_[drive]) ? 1 : -1;
         pcn_[drive] += step;
      }
      disk.SetCurrentTrack (disk.GetCurrentTrack () + step);
      state |= (unsigned char)((16 - step_rate_) << 4);
   }
   // The last drive served stays selected
   selected_us_ = 3;
}

///////////////////////////////////////////
// cSenseIntState
void FDC::SenseIntState () // 08
{
   current_command_ = C_SENSE_INT_STATE;
   for (unsigned int drive = 0; drive < 4; drive++)
   {
      unsigned char& state = drive_state_[drive];
      if ((state & kDriveInterrupt) == 0) continue;
      unsigned char st0 = (unsigned char)drive;
      if (busy_ & (1 << drive))
      {
         st0 |= 0x20;                                      // seek end
         if (state & kDriveRecalibrate) st0 |= 0x50;       // the track 0 is not found : EC
      }
      else
      {
         st0 |= 0xC0;                                      // READY has changed
      }
      if ((state & kDriveReady) == 0) st0 |= 0x48;
      state &= ~kDriveInterrupt;
      busy_ &= ~(1 << drive);
      results_[0] = st0;
      results_[1] = pcn_[drive];
      return;
   }
   // No interrupt to report : the command is invalid, ST0 is exactly #80 (uPD765 datasheet), whatever the drive,
   // the side and the ready line. A program that empties the interrupts waits for this value (acid fdctest).
   results_count_ = 1;
   index_fdc_command_ = 0;
   results_[0] = 0x80;
}

///////////////////////////////////////////
// cWriteSector
void FDC::WriteSector ()
{
   write_deleted_ = false;
   TakeDataParameters ();
   sc_array_[parameters_[0] & 0x1] = sc_;
   StartDataCommand (C_WRITE_SECTOR, true);
}

///////////////////////////////////////////
// cSenseDriveState
void FDC::SenseDriveState () // 4
{
   current_command_ = C_SENSE_DRIVE_STATE;
   SelectDrive ();
   HandleResult ( R_S3 );
}

///////////////////////////////////////////
// cWrDeletedSec
void FDC::WrDeletedSec ()
{
   WriteSector ();
   write_deleted_ = true;
}

///////////////////////////////////////////
// cRdDeletedSec
void FDC::RdDeletedSec()
{
   ReadSector ();
   read_deleted_ = true;
}

///////////////////////////////////////////
// cFormatTrack
void FDC::FormatTrack()
{
   sz_ = parameters_[1] ;  // N
   ls_ = parameters_[2] ;  // SC
   gp_ = parameters_[3] ;  // GPL
   fb_ = parameters_[4] ;  // D
   format_sector_count_ = 0;
   format_index_seen_ = false;
   // H holds 2^N, on 8 bits, the data length counter
   hd_ = (sz_ < 8) ? (unsigned char)(1 << sz_) : 0;
   // Not ready : as a FORMAT done (acid fdctest, "format (not ready)" : &14 04 01 02 for N = 2, SC = 1 on the track 20)
   sc_ = ls_;
   if (StartDataCommand (C_FORMAT_TRACK, true))
      disk_[current_drive_].SetWrite (disk_[current_drive_].GetCurrentTrack ());
}

void FDC::FormatTrackTick ()
{
   if (!disk_[current_drive_].IsDiskReady())
   {
      EndNotReady ();
      return;
   }

   bool bOnIndex = disk_[current_drive_].IsHeadOnIndex ();
   switch (current_command_phase_)
   {
      // Load the head
   case R_LOAD_HEAD:
      if (HandleLoadHead () == 1)
      {
         // Arrived : Check now the sector
         index_hole_encountered_ = 0;
         InitHandleFindIndexHole ();
      }
      break;
   case R_FIND_INDEX_HOLE:
      if (bOnIndex)
      {
         // Begin formating
         on_index_ = true;
         InitHandleFormat (MFM_GAP4_A);
      }
      break;
   case R_FORMAT:
   {
      // Index latch : set by the next index pulse. The GAP 4B is written up to it ; if the sectors already went past it (a
      // track longer than a turn : 10 x 512, or N = 6), the FORMAT ends after the GAP 3 of the last sector (FDCTOUT, real
      // 6128 : after 10 x 512 the first and the last sectors are read back, after N = 6 the data field has covered its
      // own ID). Before, the GAP 4B ran up to the end of the bitfield and wiped the whole track.
      const bool index_pulse = bOnIndex && !on_index_;
      on_index_ = bOnIndex;
      if (index_pulse)
      {
         format_index_seen_ = true;
         if (format_phase_ == MFM_GAB4_B) next_phase_ = MFM_END;
      }
      switch ((index_pulse && format_phase_ == MFM_GAB4_B) ? 1 : HandleFormat ())
      {
      case 0 :break;
      case 1: // Next
         if (next_phase_ == MFM_END)
         {
            // C H R N of the result (uPD765 microcode, 336, 395) : the registers as FORMAT leaves them. C is not used : the C of
            // the last command or, on the drive 0, the cylinder of the last SEEK, which is kept in the same register (FDCTOUT :
            // IDs with C = &0A written on the track 33 give &21) ; H holds the data length, 2^N ; R counts the sectors.
            sc_ = (unsigned char)format_sector_count_;
            EndExecution (or_ ? 1 : 0);
            break;
         }
         else
         {
            InitHandleFormat (next_phase_);
         }
         break;
      case 2: // Error ?
         // TODO
         break;
      }
      break;
   }
   default:
      break;
   }
}

bool CompareEqual (unsigned char Dfdd, unsigned char Dproc){ return Dfdd == Dproc;}
bool CompareInfEqual (unsigned char Dfdd, unsigned char Dproc){ return Dfdd <= Dproc;}
bool CompareSupEqual (unsigned char Dfdd, unsigned char Dproc){ return Dfdd >= Dproc;}

///////////////////////////////////////////
// cScanEqual
void FDC::ScanEqual()
{
   scan_func_ = CompareEqual;
   current_command_ = C_SCAN_EQUAL;
   Scan ();
}

///////////////////////////////////////////
// cScanLowOrEqual
void FDC::ScanLowOrEqual()
{
   scan_func_ = CompareInfEqual;
   current_command_ = C_SCAN_LOW_OR_EQUAL;
   Scan ();
}
///////////////////////////////////////////
// cScanHighOrEqual
void FDC::ScanHighOrEqual()
{
   scan_func_ = CompareSupEqual;
   current_command_ = C_SCAN_HIGH_OR_EQUAL;
   Scan ();

}

void FDC::Scan()
{
   const Commands command = current_command_;
   read_deleted_ = false;
   TakeDataParameters ();   // STP takes the place of DTL
   sc_array_[parameters_[0] & 0x1] = sc_;
   StartDataCommand (command, false);
}

void FDC::InitHandleCRC ()
{
#ifdef LOG_MAX
   LOG( "Begin of CRC reading...");LOGEOL;
#endif
   out_index_ = 0;
   bit_count_ = 0;
   current_command_phase_ = R_CHECK_CRC;
}

// Ret :
// 0 : Not finished
// 1 : Ok
// 2 : CRC KO
int FDC::HandleCRC ( bool bData )
{
   int ret = 0;
   // Get this bit
   if (disk_[current_drive_].NewBitAvailable () == false ) return 0;
   unsigned char c = disk_[current_drive_].GetCurrentBit ();

   // Is it a data byte ?
   if (disk_[current_drive_].IsDataBit ())
   {
      read_crc_ <<= 1;
      read_crc_ |= (c&0x01);
      /*current_data_byte_ <<= 1;
      current_data_byte_ |= (c&0x01);
      */
      ++bit_count_;

      if ( bit_count_ == 16 )
      {
#ifdef LOG_MAX
         LOG( "CRC : ");LOGB(read_crc_>>8); LOGB(read_crc_&0xFF);LOGEOL;
#endif

         if (read_crc_ == crc_.GetCRC () || (bData && or_))
         {
            // After an overrun, the data CRC is not checked (FDCTEMPS, real 6128 : &10 &00, though bytes were dropped)
            ret = 1;
         }
         else
         {
            de_ = true;
            //m_Status1 |= 0x20;
            if (bData)
               status_2_ |= 0x20;
            ret = 2;
         }
      }
   }

   return ret;

}

void FDC::InitHandleCHRN ()
{
#ifdef LOG_MAX
   LOG( "Begin CHRN Reading...");LOGEOL;
#endif
   current_command_phase_ = R_READ_CHRN;
   out_index_ = 0;
   bit_count_ = 0;
}

// 0 : Nothing
// 1 : Advance one byte
// 2 : 4 CHRN byte are read
// 3 : Error ?
int FDC::HandleCHRN ( unsigned char* out_buffer )
{
   int ret = 0;
   // Get this bit
   if (disk_[current_drive_].NewBitAvailable () == false ) return 0;
   unsigned char c = disk_[current_drive_].GetCurrentBit ();

   // Is it a data byte ?
   if (disk_[current_drive_].IsDataBit ())
   {
      current_data_byte_ <<= 1;
      current_data_byte_ |= (c&0x01);

      ++bit_count_;

      if ( bit_count_ == 8 )
      {
#ifdef LOG_MAX
         LOG( "One more byte : ");LOGB(current_data_byte_);LOGEOL;
#endif
         crc_.AddByteToCrc (current_data_byte_);
         out_buffer[out_index_ ++] = current_data_byte_;
         bit_count_ = 0;

         ret = (out_index_ == 4)?2:1;
      }
   }

   return ret;

}


void FDC::InitHandleIDAM ()
{
#ifdef LOG_MAX
   LOG( "Begin of IDAM detection\r\n");
#endif
   current_command_phase_ = R_FIND_IDAM;
   crc_.Reset ();
   sync_count_ = 0;
   bit_count_ = 0;
   first_non_0_ = false;
}

// 0 : Not finisehd yet
// 1 : Byte read
// 2 : No sync
int FDC::HandleIDAM (unsigned char *next_byte)
{
   int ret = 0;
   // Get this bit
   if (disk_[current_drive_].NewBitAvailable () == false ) return 0;
   unsigned char c = disk_[current_drive_].GetCurrentBit ();

   // Is it a data byte ?
   if (disk_[current_drive_].IsDataBit ())
   {
      if ( !first_non_0_  && c != 0)
      {
#ifdef LOG_MAX
         LOG( "First non bit detected\r\n");
#endif
         // First non 0 bit : Start to collect them
         bit_count_ = 0;
         first_non_0_ = true;
      }

      if (first_non_0_)
      {
         current_data_byte_ <<= 1;
         current_data_byte_ |= (c&0x01);

         ++bit_count_;

         // If waiting for Adress mark :
            // Otherwise check for sync
         if (current_command_phase_ != R_FIND_ADRESS_MARK && (disk_[current_drive_].IsSync()
            || (bit_count_ == 8 && current_command_phase_ == R_FIND_IDAM_FOUND)) )
         {
            // The three bytes must be A1 (225 to 229) : a sync pattern met in a data field, C2 out of phase, starts the search
            // again (Ace of Aces, track 12)
            if (current_data_byte_ != 0xA1) return 2;
#ifdef LOG_MAX
            LOG("MFM Sync Byte = ");
            LOGB(current_data_byte_); LOGEOL;
#endif
            current_command_phase_ = R_FIND_IDAM_FOUND;
            crc_.AddByteToCrc(current_data_byte_);
            // Sync : increase count
            ++sync_count_;
            bit_count_ = 0;
            // Enough ? Wait for specific byte
            if (sync_count_ == 3)
            {
               // Yes, look for the adress mark
               current_command_phase_ = R_FIND_ADRESS_MARK;
            }
         }
         else
         {
            if (current_command_phase_ == R_FIND_ADRESS_MARK)
            {
               // Adress mark ok : Next state
               if ( bit_count_ == 8 )
               {
                  crc_.AddByteToCrc (current_data_byte_);

                  *next_byte = current_data_byte_ ;
   #ifdef LOG_MAX
                  LOG( "Adress Mark = ");
                  LOGB(current_data_byte_); LOGEOL;
   #endif
                  bit_count_ = 0;
                  ret = 1;
                  if (read_sector_state_ == 0 )
                  {
                     //m_Status1 &= (~0x1); // Remove the ND flag
                  }
               }
            }
            else
            {
               if ( bit_count_ == 8 )
               {
                  // 8 more bits without any sync... Reset
#ifdef LOG_MAX
                  LOG( "Not a sync byte...");
#endif
                  bit_count_ = 0;
                  sync_count_ = 0;
                  ret = 2;
               }
            }
         }
      }
   }
   return ret;
}

void FDC::InitHandleDataMark ()
{
   current_command_phase_ = R_FIND_DAM;
   dam_bits_ = 0;
   dam_syncs_ = 0;
   dam_last_sync_ = 0;
   dam_run_start_ = 0;
   dam_mark_ = 0;
   dam_zero_ = false;
   dam_zeros_ = 0;
   previous_bit_ = 0;
}

// 0 : nothing yet ; 1 : a data mark (F8, FB) in the window, in *mark ; 3 : the first mark is another one, or too late (MA)
int FDC::HandleDataMark (unsigned char* mark)
{
   if (!disk_[current_drive_].NewBitAvailable ()) return 0;
   const unsigned char c = disk_[current_drive_].GetCurrentBit ();
   // Position from the end of the ID, in cells (16 a byte), whatever the clock / data phase
   ++dam_bits_;
   if (dam_bits_ == kDamSkipBytes * 16) index_latch_ = false;
   const unsigned char previous_cell = previous_bit_;
   previous_bit_ = c;
   if (!disk_[current_drive_].IsDataBit ()) return 0;
   // Data bits 0 with their clock, in a row : 8 make a byte 00
   dam_zeros_ = (c == 0 && previous_cell == 1) ? dam_zeros_ + 1 : 0;
   // Data shift register : the last 8 data bits
   dam_mark_ = (unsigned char)((dam_mark_ << 1) | (c & 0x01));

   if (dam_syncs_ == 0)
   {
      // The data separator locks on the preamble, taken as 00 : two data bits 1 in a row are in neither 00 nor A1, the
      // clock and data cells are swapped (as HandleSyncField does ; Discology 6.0 Plus.scp : the data field is not in phase
      // with its ID ; Harricana [RAW], track 40 : a second preamble out of phase with the first). Only a sync in phase is
      // seen : the C2 pattern that the end of the preamble and the first A1 make one cell off is not.
      if ((dam_mark_ & 0x03) == 0x03)
      {
         disk_[current_drive_].ShiftDataBit ();
      }
      // The sync detector (missing clock pattern) is only listened to once VCO SYNC is high
      else if (disk_[current_drive_].IsSync () && dam_bits_ >= (kDamOpen + 1) * 16)
      {
         dam_syncs_ = 1;
         dam_run_start_ = dam_bits_ - 16;
         dam_last_sync_ = 0;
         crc_.Reset ();
         crc_.AddByteToCrc (dam_mark_);
      }
      // A byte 00 ends the first part of the search (microcode, 18D), the only one that hears the index hole
      else if (dam_zeros_ >= 8 && dam_bits_ >= kDamZeroCells)
      {
         dam_zero_ = true;
      }
      // Then the sync must come in time, or MA, MD (213 to 218)
      if (dam_zero_ && dam_syncs_ == 0 && dam_bits_ > (kDamClose + 2) * 16) return 3;
      return 0;
   }
   // Data bits since the last byte
   if (++dam_last_sync_ != 8) return 0;
   dam_last_sync_ = 0;
   crc_.AddByteToCrc (dam_mark_);
   if (dam_syncs_ < 3)
   {
      // As for the ID mark (HandleIDAM), the two bytes after the first sync are taken as the other two, whatever their
      // clock (secutrack.hfe : only the first A1 of the data field lacks its clock)
      ++dam_syncs_;
      return 0;
   }

   // Fourth byte : the mark
   *mark = dam_mark_;
   bit_count_ = 0;
   if ((dam_mark_ == 0xF8 || dam_mark_ == 0xFB) && dam_run_start_ <= kDamClose * 16) return 1;
   return 3;
}

// Bytes of a data field the CPU gives when writing : N = 0, DTL (FDCTOUT, real 6128 : DTL 1, &40, &80 give 1, 64, 128
// bytes, &FF gives 128, no overrun)
unsigned int FDC::WriteBytesFromCpu ()
{
   if (sz_ == 0) return (sl_ > 0x80) ? 0x80 : sl_;
   return 0x80u << std::min<unsigned char>(sz_, (unsigned char)0x8);
}

// Bytes of a data field given to the CPU. N = 0 is not a MFM sector size (FDC9266 technical note 66 : "in MFM mode FDC cannot
// perform a Read/Write/format operation with 128 bytes sector (N=00)"). A real 6128 gives 80 bytes, whatever DTL (&30, &40,
// &80, &FF), and checks the CRC after 128 bytes (FDCTOUT : 128 byte fields are read without error, 80 byte ones with DE, DD ;
// READ TRACK gives 80 bytes too). The microcode (1E0, 226, 2B7) tells why : the N = 0 counter (R16) takes DTL in FM only (29B) ;
// in MFM it still holds the clock pattern of the last A1, &50.
unsigned int FDC::DataBytesToTransfer ()
{
   return (sz_ == 0) ? 0x50 : (0x80u << std::min<unsigned char>(sz_, (unsigned char)0x8));
}

void FDC::InitHandleSyncField ()
{
#ifdef LOG_MAX
   LOG( "Begin Sync Field\r\n");
#endif
   current_command_phase_ = R_FIND_SYNC_FIELD;
   sync_count_ = 0;
}

bool FDC::HandleSyncField ()
{
   bool next_step = false;
   // One byte 00, clock bits included
   if (!disk_[current_drive_].NewBitAvailable () ) return 0;
   const unsigned char c = disk_[current_drive_].GetCurrentBit ();

   if (disk_[current_drive_].IsDataBit ())
   {
      if ( c == 0 )
      {
         if ( previous_bit_ == 1 )
         {
            // Sync is ok. Count.
            ++sync_count_;
            if (sync_count_ == kIdSyncBits)
            {
               // Next step
#ifdef LOG_MAX
               LOG( "Sync over (sync bits detected).\r\n");
#endif
               next_step = true;
            }
         }
         else
         {
            // Reset of sync count
            sync_count_ = 0;
         }
      }
      else
      {
         // Shift data : Current of 0 will never be ok like that
         disk_[current_drive_].ShiftDataBit ();

         // Reset of sync count
         sync_count_ = 0;
      }
   }
   previous_bit_ = c;

   return next_step;
}

void FDC::InitHandleReadData (int size)
{
#ifdef LOG_MAX
   LOG( "Begin Read Data\r\n");
#endif
   current_command_phase_ = R_READ_DATA;
   data_to_read_ = size;
   bit_count_ = 0;
}

// 0 : Nothing to process
// 1 : Data avilable
// 2 : Last data
int FDC::HandleReadData (unsigned char* out_buffer, bool add_crc)
{
   int ret = 0;

   // Get this bit
   if (disk_[current_drive_].NewBitAvailable () == false ) return 0;

   unsigned char c = disk_[current_drive_].GetCurrentBit ();

   // Is it a data byte ?
   if (disk_[current_drive_].IsDataBit ())
   {
      current_data_byte_ <<= 1;
      current_data_byte_ |= (c&0x01);

      ++bit_count_;

      if ( bit_count_ == 8 )
      {
         -- data_to_read_;
         if (add_crc) crc_.AddByteToCrc (current_data_byte_);
         *out_buffer = current_data_byte_;
         bit_count_ = 0;

         ret = (data_to_read_ == 0)?2:1;
      }
   }
   return ret;
}

void FDC::InitHandleLoadHead ()
{
#ifdef LOG_MAX
   LOG( "Head Loading\r\n");
#endif
   current_command_phase_ = R_LOAD_HEAD;
   index_hole_encountered_ = 0;
}

int FDC::HandleLoadHead ()
{
#ifdef LOG_MAX
   LOG( "Head Loading end\r\n");
#endif
   // Nothing here ! - Always ok
   return 1;
}

void FDC::InitHandleFindIndexHole ()
{
#ifdef LOG_MAX
   LOG( "Begin Find Index Hole\r\n");
#endif
   current_command_phase_ = R_FIND_INDEX_HOLE;
}

/*int FDC::HandleFindIndexHole ( bool bOnIndex )
{
#ifdef _LOG_MAX
LOG( "Find Index Hole\r\n");
#endif
// Nothing here ! - Always ok
return bOnIndex ?1:0;
}
*/

void FDC::InitHandlePreDataWrite ()
{
#ifdef LOG_MAX
   LOG( "Begin Predata Write\r\n");
#endif
   current_command_phase_ = R_PRE_DATA_WRITE;
   write_byte_counter_ = 0;
   n0_extra_bit_ = false;
   disk_[current_drive_].Write (0x4E);
}

int FDC::HandlePreDataWrite ()
{
   int ret = 0;

   if ( disk_[current_drive_].IsWriteOver ())
   {
      ++write_byte_counter_;
      // If byte is under 22, no write : We're on the GAP
      if ( write_byte_counter_ < 22)
      {
         disk_[current_drive_].Write (0x4E);
      }
      // 22 -> 34 : 00 Sync bytes
      else if ( write_byte_counter_ < 34)
      {
         disk_[current_drive_].Write (0x00);
      }
      // 34 -> 37 : A1 sync byte
      else if ( write_byte_counter_ < 37)
      {
         if ( write_byte_counter_ == 34)
            crc_.Reset ();
         disk_[current_drive_].Write (0xA1, true);
         crc_.AddByteToCrc ( 0xA1 );
         // The first data byte is asked for at the end of the sync (microcode, 3C7, 3C8, 240), taken two bytes later
         if ( write_byte_counter_ == 36 && WriteBytesFromCpu () > 0) rqm_ = true;
      }
      // N = 0 : one data bit 1 more after the third A1 (FDCTOUT, track 25 sector C1 written by a real 6128 : A1 A1 A1,
      // the cells 01, then FB, 128 bytes and their CRC, right but one cell late : the field reads FD AA.., MA MD). It is
      // not in the CRC. PROVISIONAL (RealCpc P46) : for N = 0 the microcode runs three more instructions between the third A1
      // and the mark (23B to 240) ; that they make the serializer one bit late is not proved.
      else if ( sz_ == 0 && write_byte_counter_ == 37 && !n0_extra_bit_)
      {
         n0_extra_bit_ = true;
         --write_byte_counter_;
         disk_[current_drive_].WriteDataBit (1);
      }
      // 38 : FB/F8
      else if ( write_byte_counter_ < 38)
      {
         disk_[current_drive_].Write (write_deleted_?0xF8:0xFB);
         crc_.AddByteToCrc ( write_deleted_?0xF8:0xFB );
      }
      else
      {
         ret = 1;
      }
   }

   return ret;
}

void FDC::InitHandleWriteData ()
{
#ifdef LOG_MAX
   LOG( "Begin Data Write\r\n");
#endif
   current_command_phase_ = R_WRITE_DATA;
   write_byte_counter_ = 0;

   // N = 0, DTL = 0 : no byte is asked for, the field is filled with 00 (uPD765 microcode, 23B to 246, 3CF)
   if (WriteBytesFromCpu () == 0) data_buffer_[0] = 0;
   else if (nb_data_in_buffer_ > 0) nb_data_in_buffer_--;
   else or_ = true;
   disk_[current_drive_].Write( data_buffer_[0] );
   crc_.AddByteToCrc ( data_buffer_[0] );

   // Next byte requested, if the CPU has more to give (N = 0, DTL = 1 : one byte)
   if (WriteBytesFromCpu () > 1)
      rqm_ = true;
}

// 0 : Not finished
// 1 : Waiting for next byte
// 2 : Writing finished
// 3 : Overrun
int FDC::HandleWriteData ()
{
   int ret = 0;
   // Write next byte of data
   if ( disk_[current_drive_].IsWriteOver ())
   {
      ++write_byte_counter_;
      // End ?
      if ( write_byte_counter_ == (0x80u<<std::min<unsigned char>(sz_, (unsigned char)0x8)))
      {
         return 2;
      }
      if (write_byte_counter_ >= WriteBytesFromCpu ())
      {
         // N = 0 : after the DTL bytes of the CPU the field is filled with 00 (uPD765 datasheet, DTL), no request
         disk_[current_drive_].Write (0x00);
         crc_.AddByteToCrc (0x00);
         state_ = EXEC_PRECISE;
         return 1;
      }
      else
      {
         // Next byte
         // Overrun ?
         /*if ( m_NbDataInBuffer <= 0)
         {
            if (Sz != 0 || (write_byte_counter_ < SL))
            {
               disk_[current_drive_].Write(m_DataBuffer[0]);
            }
            crc_.AddByteToCrc(m_DataBuffer[0]);
            m_RQM = true;
            return 3;
         }
         else*/
         {
            int ret = 0;
            disk_[current_drive_].Write( data_buffer_[0] );
            crc_.AddByteToCrc ( data_buffer_[0] );
            // Get sector corresponding to CHRN
            if (nb_data_in_buffer_ <= 0)
            {
               ret = 3;
            }
            else
            {
               ret = 1;
               nb_data_in_buffer_--;
            }
            state_ = EXEC_PRECISE;

            // Data ready to be read
            if ( write_byte_counter_+1 >= WriteBytesFromCpu ())
            {
            }
            else
            {
               rqm_ = true;
            }
            return ret;
         }
      }
   }

   return ret;
}

void FDC::InitHandleWriteCrc ()
{
   current_command_phase_ = R_WRITE_CRC;
   LOG ("CRC = ");
   LOGB (crc_.GetCRC ()>>8);
   LOGB (crc_.GetCRC ()&0xFF);
   LOGEOL
      disk_[current_drive_].Write( (crc_.GetCRC ()>>8));
   write_byte_counter_ = 0;
}


int FDC::HandleWriteCrc ()
{
   int ret = 0;
   // Write next bit of computed CRC
   if ( disk_[current_drive_].IsWriteOver ())
   {
      ++write_byte_counter_;
      if ( write_byte_counter_ == 3)
      {
         // End
         ret = 1;
      }
      else if ( write_byte_counter_ == 2)
      {
         // One byte of gap after the CRC (microcode, 3DF to 3E3)
         disk_[current_drive_].Write (0x4E);
      }
      else
      {
         disk_[current_drive_].Write( (crc_.GetCRC ()&0xFF));
      }
   }

   return ret;
}
void FDC::InitHandleFormat ( MFMPhase formatPhase )
{
   format_phase_ = formatPhase;
   current_command_phase_ = R_FORMAT;

   write_byte_counter_ = 0;

   switch (format_phase_)
   {
   case MFM_GAP4_A:
      byte_is_sync_ = false;
      write_byte_counter_ = 80;
      byte_to_write_ = 0x4E;
      next_phase_ = MFM_SYNC1;
      break;
   case MFM_SYNC1:
      byte_is_sync_ = false;
      write_byte_counter_ = 12;
      byte_to_write_ = 0x00;
      next_phase_ = MFM_IAM;
      break;
   case MFM_IAM:
      byte_is_sync_ = true;
      write_byte_counter_ = 3;
      byte_to_write_ = 0xC2;
      next_phase_ = MFM_IAM2;
      break;
   case MFM_IAM2:
      byte_is_sync_ = false;
      write_byte_counter_ = 1;
      byte_to_write_ = 0xFC;
      next_phase_ = MFM_GAP1;
      break;
   case MFM_GAP1:
      byte_is_sync_ = false;
      write_byte_counter_ = 50;
      byte_to_write_ = 0x4E;
      next_phase_ = MFM_SYNC2;
      break;
   case MFM_SYNC2:
      byte_is_sync_ = false;
      write_byte_counter_ = 12;
      byte_to_write_ = 0x00;
      next_phase_ = MFM_IDAM;
      rqm_ = true;
      break;
   case MFM_IDAM:
      crc_on_ = true;
      crc_.Reset ();
      byte_is_sync_ = true;
      write_byte_counter_ = 3;
      byte_to_write_ = 0xA1;
      next_phase_ = MFM_IDAM2;
      break;
   case MFM_IDAM2:
      byte_is_sync_ = false;
      write_byte_counter_ = 1;
      byte_to_write_ = 0xFE;
      next_phase_ = MFM_CHRN;
      chrn_byte_count_ = 0;

      break;
   case MFM_CHRN:
      {
         // A byte not given in time : OR, and the FORMAT goes on to its end with the last one (uPD765 microcode, 394)
         if (nb_data_in_buffer_ > 0) nb_data_in_buffer_--;
         else or_ = true;
         // The index latch is cleared at each ID (34C) : only an index hole after the last ID ends the track
         if (chrn_byte_count_ == 0) format_index_seen_ = false;
         chrn_byte_count_ ++;
         byte_is_sync_ = false;
         byte_to_write_ = data_buffer_[0] ;
         write_byte_counter_ = 1;

         rqm_ = (chrn_byte_count_ < 4);

         next_phase_ = (chrn_byte_count_  <4)?MFM_CHRN:MFM_CRC;
         crc_cyte_ = 0;
      }
      break;
   case MFM_CRC:
      crc_on_ = false;
      crc_cyte_++;
      byte_is_sync_ = false;
      write_byte_counter_ = 1;
      if ( crc_cyte_ == 1)
      {
         byte_to_write_ = (crc_.GetCRC()>>8);
         next_phase_ = MFM_CRC;
      }
      else
      {
         byte_to_write_ = (crc_.GetCRC()&0xFF);
         next_phase_ = MFM_GAP2;
      }
      break;
   case MFM_GAP2:
      byte_is_sync_ = false;
      write_byte_counter_ = 22;
      byte_to_write_ = 0x4E;
      next_phase_ = MFM_SYNC3;
      break;
   case MFM_SYNC3:
      byte_is_sync_ = false;
      write_byte_counter_ = 12;
      byte_to_write_ = 0x00;
      next_phase_ = MFM_DAM;
      break;
   case MFM_DAM:
      crc_on_ = true;
      crc_.Reset ();
      byte_is_sync_ = true;
      write_byte_counter_ = 3;
      byte_to_write_ = 0xA1;
      next_phase_ = MFM_DAM2;
      break;
   case MFM_DAM2:
      //if (!CheckOverrun (false))
      {
         byte_is_sync_ = false;
         write_byte_counter_ = 1;
         byte_to_write_ = 0xFB;
         next_phase_ = MFM_DATA;
      }
      break;
   case MFM_DATA:
      byte_is_sync_ = false;
      write_byte_counter_ = (unsigned int)(0x80 << std::min<unsigned char>(sz_, 8)); // N > 8 : as 8, like the reads
      byte_to_write_ = fb_;
      next_phase_ = MFM_CRC2;
      crc_cyte_ = 0;
      break;
   case MFM_CRC2:
      crc_on_ = false;
      crc_cyte_++;
      byte_is_sync_ = false;
      write_byte_counter_ = 1;
      if ( crc_cyte_ == 1)
      {
         byte_to_write_ = (crc_.GetCRC()>>8);
         next_phase_ = MFM_CRC2;
      }
      else
      {
         byte_to_write_ = (crc_.GetCRC()&0xFF);
         // SC is compared for equality, after the sector (36B) : SC = 0 gives 256 sectors. After the last one there is no
         // GAP 3, the 4E go up to the index hole, one byte if it has already gone by (38A to 38F)
         ++format_sector_count_;
         next_phase_ = ((format_sector_count_ & 0xFF) == ls_) ? MFM_GAB4_B : MFM_GAP3;
      }
      break;

   case MFM_GAP3:
      byte_is_sync_ = false;
      // GPL = 0 : the byte counter of the FDC is 8 bits, so 256 bytes (microcode, 232 to 235). Before, the counter
      // wrapped to 2^32 and the FORMAT never ended (acid fdctest, "format (all GPL)")
      write_byte_counter_ = (gp_ == 0) ? 256 : gp_;
      byte_to_write_ = 0x4E;
      next_phase_ = MFM_SYNC2;
      break;
   case MFM_GAB4_B:
      // GAP 4B : the 4E bytes up to the index hole, which ends the command (uPD765 datasheet, FORMAT). Without it the end
      // of the previous track stays : a FORMAT with fewer or smaller sectors left the old sectors after the new ones, READ ID
      // found them (disquettes de test FDCRES, photo of a real CPC : READ ID gives the first new sector, C1, with the new N)
      // (the index pulse ends it, in FormatTrackTick ; the count is only a bound)
      byte_is_sync_ = false;
      write_byte_counter_ = format_index_seen_ ? 1 : disk_[current_drive_].GetSizeOfCurrentTrack() / 16 + 1;
      byte_to_write_ = 0x4E;
      next_phase_ = MFM_END;
      break;
   default:
      break;
   }

   //LOGB(byte_to_write_);
   if (state_ != RESULT)
   {
      if (crc_on_)
      {
         crc_.AddByteToCrc(byte_to_write_);
      }

      disk_[current_drive_].Write(byte_to_write_, byte_is_sync_);
   }
}

// Write x byte on the disk.
// 0 if not finished
// 1 if finished
// 2 if error
int FDC::HandleFormat ()
{
   int ret = 0;
   if ( disk_[current_drive_].IsWriteOver ())
   {
      --write_byte_counter_;
      if ( write_byte_counter_ == 0)
      {
         ret = 1;
      }
      else
      {
         if ( crc_on_ )
         {
            crc_.AddByteToCrc(byte_to_write_);
         }
         //LOGB(byte_to_write_);
         disk_[current_drive_].Write (byte_to_write_, byte_is_sync_);
      }
   }
   return ret;
}

IDisk::AutorunType FDC::GetAutorun(unsigned int driveNumber, char * buffer, unsigned int size_of_buffer)
{
   return disk_[driveNumber].GetAutorun (buffer, size_of_buffer);
}

unsigned char FDC::GetStatus0 ()
{
   // US0, US1 and HD of the command (HD also on a single sided drive, where the side stays 0 : acid fdctest, "format (ss)",
   // READ ID with HD = 1 gives ST0 = #04), NR, interrupt code
   unsigned char st0 = hu_ | (head_select_ << 2);
   if (not_ready_) st0 |= NR;
   st0 |= (interrupt_code_<<6);
   return st0;
}

void FDC::ResetStatus()
{
   interrupt_code_ = 0;
   status_2_ = 0;
   not_ready_ = false;
   ma_ = false;
   nw_ = false;
   nd_ = false;
   or_ = false;
   de_ = false;
   en_ = false;
}


unsigned char FDC::GetStatus1()
{
   unsigned char st1 = 0;

   // MA : Missing adress Mark
   if (ma_) st1|= 0x01;
   // NW : Not Writeable
   if (nw_) st1|= 0x02;
   // ND : No Data
   if (nd_) st1|= 0x04;
   // Not used (0)
   // OR : Over run
   if (or_) st1|= 0x10;
   // DE : Data Error
   if (de_) st1|= 0x20;
   // Not used (0)
   // EN : End of Track
   if (en_) st1|= 0x80;

   return st1;
}

unsigned char FDC::GetStatus2()
{
   unsigned char st2 = status_2_;

   return st2;
}
unsigned char FDC::GetStatus3 ()
{
   unsigned char st3 = 0;
   // US0, US1, HD : as given by the command (uPD765 microcode, 022)
   st3 |= hu_ | (head_select_ << 2);
   // TS
   if (disk_[current_drive_].DoubleSided () == false) st3|= 0x8;
   // T0
   if ( disk_[current_drive_].GetCurrentTrack() == 0) st3|= 0x10;
   // RY
   if ( disk_[current_drive_].IsDiskReady() ) st3|= 0x20;
   // WP
   if (disk_[current_drive_].IsWriteProtected()) st3|= 0x40;
   // FT

   // todo : check condition for FT signal !
   if (disk_[current_drive_].IsDiskPresent() == false) st3 |= 0x80;

   return st3;
}


void FDC::HandleResult ( int resultNeeded )
{
   int index_result = 0;

   if ( resultNeeded&R_S0)
   {
      results_[index_result++] = GetStatus0 ();
   }

   if ( resultNeeded&R_S1)
   {
      results_[index_result++] = GetStatus1();
   }

   if ( resultNeeded&R_S2)
   {
      results_[index_result++] = GetStatus2();
   }

   if ( resultNeeded&R_S3)
   {
      results_[index_result++] = GetStatus3 ();
   }

   if ( resultNeeded&R_TR)
   {
      results_[index_result++] = tr_;
   }

   if ( resultNeeded&R_HD)
   {
      results_[index_result++] = hd_;//disk_[current_drive_].GetSide();
   }

   if ( resultNeeded&R_LS)
   {
      results_[index_result++] = sc_;//LS;
   }

   if ( resultNeeded&R_SZ)
   {
      results_[index_result++] = sz_;
   }
}

