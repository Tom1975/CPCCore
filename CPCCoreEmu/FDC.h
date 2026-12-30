#pragma once

#include <stdint.h>

#include "CRC.h"
#include "IComponent.h"

#define CPCCOREEMU_API

#include "ILog.h"
#include "DiskGen.h"
#include "Inotify.h"
#include "ILoadingProgress.h"

#define NB_DRIVES  2

class CPCCOREEMU_API FDC : public IComponent, public ILoadingProgress
{
   friend class MachineState;

friend class EmulatorEngine;
friend class CSnapshot;
public:
   FDC(void);
   ~FDC(void);

   void Init (DskTypeManager * disk_type_manager);
   void Reset ();
   void SetLog ( ILog* log) ;
   void SetNotifier(IFdcNotify * notifier) { notifier_ = notifier; }
   void Out (unsigned short addr, unsigned char data);
   unsigned char In ( unsigned short addr );

   virtual void SetProgress(int progress) {load_progress_ = progress;};
   virtual int GetCurrentProgress() { return load_progress_; }

   int LoadDisk ( unsigned int drive_number, const char* file_path, bool delayed = true);
   int LoadDisk ( unsigned int drive_number, DataContainer* container, bool delayed = true);
   int CompareDriveAandB();

   const char* GetDiskPath (unsigned int drive_number);
   int LoadDiskDelayed ( );
   void WriteDisk ( unsigned int drive_number );
   void WriteDiskAs ( unsigned int drive_number, const char* file_path, const FormatType* format);
   void EjectDisk (unsigned int drive_number);

   IDisk::AutorunType GetAutorun(unsigned int drive_number, char * buffer, unsigned int size_of_buffer);

   void InsertBlankDisk ( unsigned int drive_number, IDisk::DiskType );

   unsigned int Tick ( /*unsigned int nbTicks = 1*/); // Add 1 ms to the timer

   // 0 : Not present;  1 : No; 2 : Read; 3 : Write
   int IsRunning (int drive );
   bool IsDiskModified (unsigned int drive_number){return disk_[drive_number].IsDiskModified();}
   bool IsDiskPresent ( int drive );

   void SetCurrentTrack ( unsigned int drive_number, int track)
   {
      disk_[drive_number].SetCurrentTrack (track);
      pcn_[drive_number] = pcn_[drive_number + 2] = (unsigned char)track;
   };
   int GetCurrentDrive () {return hu_;};
   int GetCurrentSector (unsigned int drive_number) { return (drive_number<NB_DRIVES)?sc_array_[drive_number]:0;};
   int GetCurrentTrack (unsigned int drive_number) { return (drive_number<NB_DRIVES)?disk_[drive_number].GetCurrentTrack ():0; };
   int GetCurrentSide (unsigned int drive_number) { return (drive_number<NB_DRIVES)?disk_[drive_number].GetCurrentSide ():0;};
   void FlipDisk (unsigned int drive_number);

   unsigned int GetNbDrives () { return NB_DRIVES;};

   // Protection status
   bool IsDiskWriteProtected ( int drive_number ) { return (drive_number<NB_DRIVES)?disk_[drive_number].IsWriteProtected():false;}
   void SetWriteProtection ( bool bOn, int drive_number ) { if (drive_number<NB_DRIVES) disk_[drive_number].SetWriteProtect ( bOn);}

   void SetMotor ( bool on);
   bool IsMotorOn () { return disk_[0].IsMotorOn ();}

   IDisk* GetIDisk(int drive) { return (drive < NB_DRIVES) ? disk_[drive].GetDisk() : nullptr; }
   int    GetNbTracks(int drive, int side) { return (drive < NB_DRIVES) ? disk_[drive].GetNbTracks(side) : 0; }

   // Debug accessors
   unsigned char GetDebugStatus0() { return GetStatus0(); }
   unsigned char GetDebugStatus1() { return GetStatus1(); }
   unsigned char GetDebugStatus2() { return GetStatus2(); }
   unsigned char GetDebugStatus3() { return GetStatus3(); }
   unsigned char GetMainStatus() const { return main_status_; }

protected:

   int load_progress_;
   void HandleResult (int result_needed );

   void ResetStatus();

   unsigned char GetStatus0 ();
   unsigned char GetStatus1();
   unsigned char GetStatus2();
   unsigned char GetStatus3 ();

   IFdcNotify* notifier_;
   ILog* log_ ;
   enum TransfertType
   {
      WRITE = 0,
      READ = 1,
      NONE = 2
   };

   enum Seek
   {
      NOCHANGE,
      READWRITE,
      SEEK,
      RECAL,
      SENSEINTSTATE
   };


   typedef struct {
      unsigned char param_number;
      unsigned char result_number;
      TransfertType transfer_type;
      void (FDC::* func)();
      unsigned int timing_before;
      unsigned int timing_after;
      Seek seek_cmd;
   } FDCCommand;


   FDCCommand FillStructFDCCommand(unsigned char ParamNumber, unsigned char ResultNumber, TransfertType TransfertType, void (FDC::* func)(), unsigned int timingBefore, unsigned int timingAfter, Seek bSeek = NOCHANGE)
   {
      FDCCommand op;
      op.param_number = ParamNumber;
      op.result_number = ResultNumber;
      op.transfer_type = TransfertType;
      op.func = func;
      op.timing_before = timingBefore;
      op.timing_after = timingAfter;
      op.seek_cmd = bSeek;
      return op;
   };

#define NB_COMMAND_MAX 0xff
   FDCCommand fdc_command_ [NB_COMMAND_MAX];

   enum Phase
   {
      INSTRUCTION,
      PARAMETER,
      TIMING_BEFORE,
      EXEC,
      TIMING_AFTER,
      RESULT,
      EXEC_PRECISE
   };

   Phase state_;
   unsigned char instruction_;
   bool mt_;
   bool mf_;
   bool sk_;

   bool motor_on_;

   unsigned int nb_data_in_buffer_;
   unsigned int nb_data_offset_;
   unsigned char data_buffer_ [1/*32*1024*/];

   unsigned char parameters_[9];
   unsigned char results_[7];
   unsigned char parameters_count_;
   unsigned char results_count_;
   unsigned int index_fdc_command_;
   unsigned int step_rate_;
   bool dma_disable_;

   // Status
   bool ma_;
   bool nw_;
   bool nd_;
   bool or_;
   bool de_;
   bool en_;

   bool not_ready_ = false;
   unsigned char status_2_;

   unsigned char hu_;
   // C, H, N and EOT (tr_, hd_, sz_, ls_) are also the cylinders to reach of the drives 0 to 3 (TargetCylinder)
   unsigned char tr_;
   unsigned char hd_;
   unsigned char head_select_ = 0;   // HD of the command (bit 2 of its first parameter), given back in ST0

   unsigned char sc_;
   unsigned char sz_;
   unsigned char ls_;
   unsigned char gp_;
   unsigned char sl_;
   unsigned char fb_;

   // Internal signals
   unsigned char interrupt_code_; // 2 bits only.

   // Disk buffer
   void CleanDisk ();


   //Disk m_CurrentDisk;
   unsigned char busy_;          // drives seeking : bits 0 to 3 of the main status

   // Seeks and polling of the drives (uPD765 microcode, https://github.com/dbalsom/uPD765)
   unsigned char drive_state_[4] = {};   // bits 7-4 : timer events counted ; bit 3 : recalibrate ; 2 : READY seen ; 0 : interrupt
   unsigned char pcn_[4] = {};           // present cylinder
   unsigned char selected_us_ = 0;       // drive selected last
   unsigned char& TargetCylinder (unsigned int drive);
   void StartSeek (bool recalibrate, unsigned char cylinder);
   void ServiceDrives ();

   // Command functions
   void TimingBeforePhase ();
   void TimingAfterPhase ();
   void ExecPhase ();
   void ResultPhase ();

   void ReadTrack ();
   void SpecifySpdDma();
   void SenseDriveState ();
   void WriteSector ();
   void ReadSector ();
   void Recalib ();
   void SenseIntState ();
   void WrDeletedSec ();
   void ReadId();
   void RdDeletedSec();
   void FormatTrack();
   void SeekTrackN();
   void ScanEqual();
   void ScanLowOrEqual();
   void ScanHighOrEqual();


   // Registers
   unsigned char main_status_;
   unsigned char data_register_;

   // Inner values
   bool cb_;
   // Request for master : 1 = ready for next byte
   //
   bool rqm_;
   bool dio_;
   bool exm_;

   // Timing : Counter
   unsigned int delay_for_instruction_;
#if defined (__unix) || (RASPPI) || (__APPLE__)
   uint64_t  time_for_bad_instruction_;
#else   
   unsigned __int64 time_for_bad_instruction_;
#endif

   ////////////////////////////////////
   //
   // Extended FDC : Precise timings.

   // Head load. The uPD765 of the CPC is clocked at 4 MHz : the datasheet times (8 MHz) are doubled.
   // Its internal timer gives an event every 2.048 ms. A read/write command waits for the head :
   // - head unloaded : HLT x 2 events, 1.8 to 3.8 ms with the HLT = 1 of AMSDOS (64nops) ;
   // - head still loaded (less than HUT x 16 events after the end of the previous execution) : ~100 us.
   unsigned int timer_phase_;          // FDC ticks (2 us) since the last event of the internal timer
   bool timer_event_ = false;          // event not taken yet
   unsigned int start_delay_;          // FDC ticks before the execution of the command starts, head loaded
   unsigned int head_load_count_ = 0;  // timer events before it starts, head unloaded
   bool head_loaded_;
   unsigned char head_count_ = 0;      // timer events before the head unloads (0 : not counting)
   unsigned char hut_;                 // Specify : head unload time
   unsigned char hlt_ = 2;             // Specify : head load time, second byte without ND
   bool start_dio_;                    // DIO of the command, set once EXM is up (status #30 then #70)
   bool start_dio_pending_;
   unsigned int data_service_ticks_;   // FDC ticks left to read the offered data byte
   unsigned int result_gap_;           // FDC ticks since a result byte was read (0 : none), RQM down meanwhile
   bool result_last_;                  // that byte was the last result byte
   void StartExecution();
   void BeginExecution ();
   void ServiceTimer ();

   // Definition of commands
   typedef enum  {
            C_NONE,
            C_READ_TRACK,
            C_SPECIFY_SPDDMA,
            C_SENSE_DRIVE_STATE,
            C_WRITE_SECTOR,
            C_READ_SECTOR,
            C_RECALIB,
            C_SENSE_INT_STATE,
            C_WR_DELETED_SEC,
            C_READ_ID,
            C_DELETED_SEC,
            C_FORMAT_TRACK,
            C_SCAN_EQUAL,
            C_SCAN_LOW_OR_EQUAL,
            C_SCAN_HIGH_OR_EQUAL,
            C_SEEK_TRACK
            } Commands;
   Commands current_command_;

   bool IsScan ();
   bool IsDataCommand ();
   bool SectorAlreadyExists ( unsigned int cpt, unsigned int side, unsigned int i, unsigned int s, unsigned int *covering, unsigned int last_valid_data);

   unsigned int index_hole_encountered_;

   bool read_deleted_;
   bool write_deleted_  ;

   unsigned short read_crc_;

   ////////////////////////////////////////
   // Data commands
   void SelectDrive ();
   bool StartDataCommand (Commands command, bool write);
   void TakeDataParameters ();
   void EndExecution (unsigned char interrupt_code);
   void EndNotReady ();
   bool IsSearching ();
   bool SearchStoppedByNotReady ();
   bool HandleIndexHole ();
   void InitHandleSkipBytes (unsigned int bytes);
   bool HandleSkipBytes ();
   void NextSector ();
   void HandleId (const unsigned char* id);
   void HandleIdCrc (bool crc_ok);
   void HandleMark (unsigned char mark);
   void HandleDataByte (unsigned char assembled, bool last);
   void EndOfSector ();
   void DataCommandTick ();
   bool index_latch_ = false;          // index hole seen, not taken into account yet
   bool sector_cm_ = false;            // the mark of the current sector is not the one of the command

   // scan
   // comparison functions
   // Scan tick
   typedef bool (*ScanCompareFunc)(unsigned char dfdd, unsigned char dproc);
   bool scan_equal_ = false;           // the bytes of the sector are equal to the ones of the CPU so far
   bool scan_met_ = false;             // they meet the condition of the command
   ScanCompareFunc scan_func_;
   void Scan();

   using SectorPhase = enum  {
      R_LOAD_HEAD,
      R_FIND_SECTOR,
      R_FIND_INDEX_HOLE,
      R_WAIT_FOR_BYTES,
      R_READ_BYTE,
      R_WRITE_BYTE,
      R_FORMAT,
      R_WAIT_FOR_NEXT_SECTOR,
      R_WAIT_GAP3,
      R_FIND_SYNC_FIELD,
      R_FIND_IDAM,
      R_FIND_ADRESS_MARK,
      R_FIND_IDAM_FOUND,
      R_READ_CHRN,
      R_CHECK_CRC,
      R_FIND_DAM,
      R_READ_DATA,
      R_PRE_DATA_WRITE,
      R_WRITE_DATA,
      R_WRITE_CRC,
      R_SKIP_BYTES,
      R_SKIP_DATA
   };

   typedef enum
   {
      MFM_GAP4_A,
      MFM_SYNC1,
      MFM_IAM,
      MFM_IAM2,
      MFM_GAP1,
      MFM_SYNC2,
      MFM_IDAM,
      MFM_IDAM2,
      MFM_CHRN,
      MFM_CRC,
      MFM_GAP2,
      MFM_SYNC3,
      MFM_DAM,
      MFM_DAM2,
      MFM_DATA,
      MFM_CRC2,
      MFM_GAP3,
      MFM_GAB4_B,
      MFM_END
   } MFMPhase;

   // Format track
   void FormatTrackTick ();
   MFMPhase format_phase_;
   unsigned int format_sector_count_ ;

   void SetFixedSpeed ( bool fixed_speed) { for (int i =0; i < NB_DRIVES; i++) disk_[i].SetFixedSpeed(fixed_speed);};

   /////////////////////////////////////////////////////////////////////
   // Disks
   DiskGen disk_ [NB_DRIVES];
   unsigned char sc_array_[NB_DRIVES];

   int current_drive_;

   CRC crc_;

   SectorPhase current_command_phase_;

   unsigned char previous_bit_;
   unsigned char sync_count_;
   unsigned char current_data_byte_;
   unsigned char bit_count_;
   unsigned int out_index_;
   unsigned int data_to_read_;
   unsigned int data_to_return_;
   bool first_non_0_ ;
   int read_sector_state_;

   // Write data :
   int write_byte_counter_;

   void InitHandleSyncField ();
   bool HandleSyncField ();

   void InitHandleIDAM ();
   int HandleIDAM (unsigned char *next_byte);

   // Data address mark after an ID (READ DATA). After the CRC of the ID the FDC drops VCO SYNC (uPD765 application note,
   // 1979, "Data recovery circuits") : the data separator is held at its centre frequency and no sync is seen. A byte counter
   // runs from the end of the ID ; the A1 A1 A1 run is seen only if it starts on byte kDamOpen or later, and the first mark
   // seen decides : a data mark (F8 / FB) whose run starts on byte kDamClose at the latest gives the data field, any other
   // mark (an ID, or a data mark too late) ends the command with MA, MD. Measured on a real 6128 (FDCTOUT, tracks 27 and 28,
   // gaps of 4E and 00 between the ID and the data field) : runs on bytes 24 and 28 are missed, 30 to 41 are read, 43 is MA,
   // 41 and 42 are random (DE, MA). PROVISIONAL : the exact bytes on which VCO SYNC rises and the window closes are not
   // measured, kDamOpen is 29 or 30, kDamClose 41 or 42 (RealCpc README, P44). The microcode
   // passes over 26 bytes after the ID (201 to 210), which fits kDamOpen ; its time limit starts at the first byte 00 seen (211).
   static constexpr unsigned int kDamOpen = 29;
   static constexpr unsigned int kDamClose = 41;
   void InitHandleDataMark ();
   int HandleDataMark (unsigned char* mark);
   unsigned int DataBytesToTransfer ();
   unsigned int WriteBytesFromCpu ();
   bool n0_extra_bit_ = false;         // N = 0 write : the data bit 1 after the third A1 is written
   unsigned int dam_bits_ = 0;         // cells since the end of the ID CRC
   unsigned int dam_syncs_ = 0;        // A1 of the run seen so far
   unsigned int dam_last_sync_ = 0;    // data bits since the last byte of the run
   unsigned int dam_run_start_ = 0;    // first cell of the run
   unsigned char dam_mark_ = 0;
   unsigned int dam_zeros_ = 0;        // data bits 0 in a row, with their clock
   bool dam_zero_ = false;             // a byte 00 was seen : the sync is awaited
   unsigned char search_st2_ = 0;      // WC, BC of the IDs gone by during the search of a sector
   bool id_mark_seen_ = false;         // an ID address mark was seen since the start of the command

   void InitHandleCHRN ();
   int HandleCHRN ( unsigned char* out_buffer );

   void InitHandleCRC ();
   int HandleCRC ( bool data = false );

   void InitHandleReadData (int size);
   int HandleReadData (unsigned char* out_buffer, bool add_crc = true);

   void InitHandleLoadHead ();
   int HandleLoadHead ();

   void InitHandleFindIndexHole ();

   void InitHandlePreDataWrite ();
   int HandlePreDataWrite ();

   void InitHandleWriteData ();
   int HandleWriteData ();

   void InitHandleWriteCrc ();
   int HandleWriteCrc ();

   void InitHandleFormat (MFMPhase format_phase );
   int HandleFormat ();

   unsigned char byte_to_write_;
   bool byte_is_sync_;
   MFMPhase next_phase_;
   bool crc_on_;

   int chrn_byte_count_ ;
   bool format_index_seen_ = false;  // FORMAT : the index hole went by since the start of the track
   int crc_cyte_;

   // Delayed loading
   bool delayed_load_;
   IDisk* disk_to_load_;
   int delayed_load_count_ ;
   unsigned int delayed_load_drive_ ;

   bool delayed_load_container_;
   std::string delayed_load_filepath_; // [MAX_PATH];
   
   bool on_index_;
};
