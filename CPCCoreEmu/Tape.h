#pragma once

#include <stdint.h>
#include <vector>

#include "IConfiguration.h"
#include "IComponent.h"
#include "ILog.h"
#include "IDirectories.h"
#include "ISound.h"
#include "VGA.h"
#include "Inotify.h"
#include "ITapeOut.h"
#include "ILoadingProgress.h"

class PPI8255;

// Tape input of the CPC 6128 (EAR, J306 pin 4), from the Amendment Service Manual, "CPC6128 TAPE/SOUND section" :
//  - EAR -> R312 100 -> C314 100 nF -> node X, biased by R310 18k (to VCC') and R313 10k (to GND), clamped by
//    D301 (to VCC') and D302 (to GND) -> IC301 (LA6358) pin 7, non-inverting input.
//  - Pin 6, inverting input : node Y, R311 18k / R314 10k, decoupled by C315 22 uF, and fed back from the output
//    (pin 8) through R307 47k.
//  - Pin 8 is CRDDATA, read by the PPI (port B, bit 7).
// C314 and R310 // R313 make a first order high-pass at 244 Hz. The comparator has no hysteresis : R307 goes to
// the decoupled reference, so the threshold only follows the mean of the output (22 uF x 5.6k = 0.12 s). Its span,
// 0.42 V from a low to a high output, centres the threshold on the bias of X for a 50 % duty cycle.
// The LA6358 is an operational amplifier used open loop, not a comparator : its output moves at 2.pi.GBW.(X - Y),
// within its slew rate. A few millivolts past the threshold for a few microseconds (noise on a slow edge) do not
// bring it to the threshold of the PPI.
// The deck is outside of the model : a WAV of a deck holds the signal it gives on EAR.
class EarInputStage
{
public:
   // frequency : of the samples ; volts_per_unit : volts on EAR for a sample of 1
   void Prepare(double frequency, double volts_per_unit);
   // Replaces each sample by what the PPI reads at its time : 1 high, -1 low
   void Filtrer(double* array, unsigned int nb_samples);

   // Volts on EAR for the loud blocks of a deck recording (PROVISIONAL : the level the volume of the deck gives
   // is not known ; 0.3 to 3 V peak read the corpus alike)
   static constexpr double kPeakVolts = 1.0;

private:
   static constexpr double kVcc = 5.0;          // VCC' : 5 V through R309 56 ohms, ~1 mA
   static constexpr double kR312 = 100.0;
   static constexpr double kRx = 1.0 / (1.0 / 18e3 + 1.0 / 10e3);  // R310 // R313
   static constexpr double kBias = kVcc * 10.0 / 28.0;            // node X without signal
   static constexpr double kC314 = 100e-9;
   static constexpr double kRy = 1.0 / (1.0 / 18e3 + 1.0 / 10e3 + 1.0 / 47e3);  // R311 // R314 // R307
   static constexpr double kC315 = 22e-6;
   static constexpr double kDiode = 0.6;
   static constexpr double kOutHigh = 3.5;      // LA6358 output high, on 5 V : VCC - 1.5 V
   // PROVISIONAL : the LM358 typical values (the LA6358 is its equivalent)
   static constexpr double kGbw = 1e6;          // Hz, unity gain bandwidth
   static constexpr double kSlewRate = 0.3e6;   // V/s
   static constexpr double kPpiThreshold = 1.4; // V, input of the 8255 (TTL levels)
   // The EAR signal is taken as linear between two samples, over this number of steps
   static constexpr unsigned int kSteps = 16;
   double volts_per_unit_ = 1.0;
   double decay_x_ = 0.0;         // C314 through R312 + R310 // R313
   double decay_clamped_ = 0.0;   // C314 through R312, a diode conducting
   double decay_y_ = 0.0;
   double gain_step_ = 0.0;
   double slew_step_ = 0.0;
   bool started_ = false;
   double c314_ = 0.0;            // voltage across C314, EAR side minus X side
   double y_ = 0.0;
   double output_ = 0.0;          // pin 8
   double previous_ = 0.0;        // last sample, in volts
};

class CTape : public IComponent, public IExternalSource, public ILoadingProgress
{
   friend class MachineState;

public:
   CTape(void);
   virtual ~CTape(void);

   void SetLog ( ILog* log ) {log_ = log;};
   void SetNotifier ( IFdcNotify* notify_tape){tape_notifier_ = notify_tape;}
   void SetVGA ( GateArray* gate_array) { gate_array_ = gate_array; }
   void Reset ();
   void Init(IDirectories* directories, ITapeOut * ppi, IConfiguration * configuration_manager) {
      directories_ = directories;  ppi8255_ = ppi; configuration_manager_ = configuration_manager;
   }


   virtual bool SoundOn(){ return motor_on_&&play_;}
   virtual double GetSoundVolume ();

   /////////////////////
   // External actions :
   int GetLastEjectPosition  ();
   int GetNbBlocks ();
   int GetBlockPosition (unsigned int num_block);
   char* GetTextBlock (unsigned int num_block);

   void Eject ();
   bool IsTapeInserted () { return tape_array_ != nullptr;}

   bool IsTapeChanged() { return tape_changed_; }
   // RECORD
   void Record ();
   // Nothing to flush: Tick() keeps the current entry's length up to date on
   // every call. Safe before Record()'s deferred start has engaged, which
   // cancels the arm rather than entering record mode.
   void StopRecord ();
   bool IsRecordOn (){ return record_; };

   // PLAY
   void Play ();
   bool IsPlayOn (){ return play_; };

   // REWIND
   void Rewind ();
   bool IsRewindOn (){ return false; };

   // FAST FORWARD
   void SetTapePosition ( unsigned int nb_sec_from_begining);
   void FastForward();
   bool IsFastForwardOn (){ return false; };

   // STOP EJECT
   void StopEject ();
   bool IsEjectOn (){ return false; };

   // PAUSE
   void Pause ();
   bool IsPauseOn (){ return false; };

   // Insert new tape. Default duration matches a real C15-style 20 minute
   // blank tape; a shorter one is useful for tests that need the initial
   // silent span to run out quickly.
   void InsertBlankTape (unsigned long long duration_in_ticks = 20LL * 60LL * 4000000LL);

   int CompareToTape(CTape* other_tape);
   int InsertTape(unsigned char * buffer, unsigned int size);
   int InsertTape(IContainedElement* element);
   int InsertTape (const char* filepath );
   int InsertTapeDelayed();

   void SetMotorOn ( bool on ) ;
   bool GetMotor () { return motor_on_; };

   // Intrenal timing actions
   unsigned int Tick ();     // Tick is every z80 tick (4mhz)

   unsigned int LengthOfTape (){return tape_length_;};
   unsigned int GetCounter (){return counter_sec_;};
   const char* GetTapePath () { return current_tape_.c_str(); };

   bool IsSaveAvailable () {return nb_inversions_ > 0;};

   // Debug signal access
   struct DebugFlux {
      unsigned long long length;
      unsigned long long place;
      unsigned short blockNumber;
      unsigned char  blockType;
      bool high;
   };
   unsigned int GetTapePosition()  const { return tape_position_; }
   unsigned int GetNbInversions()  const { return nb_inversions_; }
   int GetCurrentBlock()           const { return current_block_; }
   int GetCurrentBlockType()       const { return current_block_type_; }
   bool GetFlux(unsigned int idx, DebugFlux& out) const {
      if (!tape_array_ || idx >= nb_inversions_) return false;
      out.length      = tape_array_[idx].length;
      out.place       = tape_array_[idx].place;
      out.blockNumber = tape_array_[idx].block_number;
      out.blockType   = tape_array_[idx].block_type;
      out.high        = tape_array_[idx].high;
      return true;
   }
   void SaveAsWav (const char* filepath);
   void SaveAsCdtDrb (const char* filepath);
#ifndef NOZLIB
   void SaveAsCSW (const char* filepath, unsigned char  type, unsigned char version);
#endif
   void SaveAsCdtCSW (const char* filepath);

   void SetPolarityInversion (bool set){polarity_inversion_ = set;};
   bool GetPolarityInversion (){return polarity_inversion_ ;};

   virtual void SetProgress(int progress) { load_progress_ = progress; };
   virtual int GetCurrentProgress() { return load_progress_; }

   int counter_sec_;
   unsigned int tape_length_;

   // Model of the tape input of the CPC, applied to the ideal pulses of a CDT/TZX : the
   // signal goes through an AC coupled amplifier and a comparator (LA6324) before the PPI.
   // The defaults are those of the filter formerly used for WAV files ; they load the CDT corpus.
   struct InputModel
   {
      bool enabled = true;
      double fc_high_pass = 700.0;    // Hz : AC coupling
      double fc_low_pass = 6200.0;    // Hz : bandwidth of the read chain
      double hysteresis = 0.1;        // comparator thresholds, for a square of amplitude 1
      // Only the pulse blocks (0x12, 0x13, 0x14), whose lengths are the ideal ones written
      // on the tape. The standard and turbo blocks (0x10, 0x11) are often timed on the
      // read signal, which already carries this shift (Eswat : sync 1032T/397T).
      bool pure_pulses_only = true;
   };
   static void SetInputModel(const InputModel& model) { input_model_ = model; }

   // What a WAV or VOC holds : the line output of a tape deck (through the input stage of the CPC), or the signal
   // of the PPI (a square, only compared to its middle). Auto tells them from the shape of the signal.
   enum class WavInput { Auto, Deck, Ppi };
   static void SetWavInput(WavInput input) { wav_input_ = input; }
   static WavInput GetWavInput() { return wav_input_; }

   // Below this share of samples between the two levels, the recording is the square the PPI reads
   static constexpr double kSquareThreshold = 0.12;
   class SignalShape
   {
   public:
      explicit SignalShape(double frequency);
      void Add(double value);
      // Share of the samples, in the 10 ms blocks with a signal, within 25 % of the middle of the block
      double TransitionRatio() const;
      // Peak amplitude of the loud blocks (half their span, 95th percentile)
      double Level() const;
      bool IsSquare() const;
   private:
      struct Block { double span; unsigned int transition; };
      size_t block_size_;
      std::vector<double> block_;
      std::vector<Block> blocks_;
      double LoudSpan() const;
   };

   // Mechanics of the tape deck : the tape does not reach its speed as soon as the motor
   // is powered. Durations of the linear speed ramps, in ticks (4 MHz) ; 0 gives an
   // instantaneous speed. The firmware allows two seconds for the tape to reach full speed
   // (CAS START MOTOR) ; 600 ms loads the whole tape corpus, from 400 to 700 ms.
   struct Mechanics
   {
      double spin_up = 600.0 * 4000.0;
      double run_down = 0.0;
   };
   static void SetMechanics(const Mechanics& mechanics) { mechanics_ = mechanics; }
   static const Mechanics& GetMechanics() { return mechanics_; }
   static const InputModel& GetInputModel() { return input_model_; }

protected:
   void ClearList ();
   void ComputeLenghtOfTape ();
   void PushPulse (int length , bool no_ratio = false );
   // Moves every edge to the time the PPI sees it, through the input model
   void ApplyInputModel ();
   static InputModel input_model_;
   static WavInput wav_input_;
   static Mechanics mechanics_;
   // Tape speed, from 0 to 1, and the fraction of tick not yet played
   double speed_ = 0.0;
   double advance_carry_ = 0.0;
   int TimeToCover(int length) const;
   void PushPause (int length );
   void PushBit ( unsigned char bit );
   void PushByte ( unsigned char byte );

   int LoadWav (unsigned char* buffer, size_t size);
   int LoadWav(const char* filepath);
   int LoadTap (unsigned char* buffer, size_t size);
   int LoadTap(const char* filepath);
   int LoadTZX(unsigned char* buffer, size_t size);
   int LoadTZX (const char* filepath);
   int LoadCSW (unsigned char* buffer, size_t size);
   int LoadCSW(const char* filepath);
   int LoadVOC (unsigned char* buffer, size_t size);
   int LoadVOC(const char* filepath);


   void AddSample ( unsigned int value,  double frequency , int& lenght);

   void HandleVOCData ( bool first, unsigned char* buffer, unsigned int data_length, unsigned char codec_id, double sample_rate, unsigned char nb_channels, unsigned char bit_per_sample
      , EarInputStage* input_stage);
   int DecodeCSWBloc  ( unsigned char* buffer, unsigned int length, unsigned int sample_rate, unsigned char compress_type, unsigned int num_pulse );
   void DecodeTapBuffer ( unsigned char* tap_buffer, size_t length, unsigned char used_bit_in_last_byte );
   unsigned int DecodeTapBlock (unsigned char* tap_buffer, unsigned int offset, size_t length );

   double GetSampleValue ( unsigned char *chunk, unsigned int *offset, int nb_channels, int bit_per_sample );
   int SampleToPPI ( double val );
   // input_stage : the EAR input the samples go through (a deck recording), nullptr for a square of the PPI
   int ConvertSampleArray(bool first_call, double* value_array, int nb_samples, double frequency, EarInputStage* input_stage);
   bool UsePpiConversion(const SignalShape& shape);



   // Tape has been changed ?
   bool tape_changed_;

   // Loading interthread
   bool pending_tape_;
   unsigned char* tape_buffer_to_load_;
   unsigned int tape_buffer_size_;

   ITapeOut * ppi8255_;
   GateArray* gate_array_;
   ILog* log_ ;
   IFdcNotify* tape_notifier_;
   // Inversion handling

   // Internal data
   // Tape data. Here is recorded the length between two signal inversion, in Tick value.
#pragma pack(push)
   typedef struct
   {
#if defined (__unix) || (RASPPI) || (__APPLE__)
      uint64_t length;
      uint64_t place;
#else
      unsigned _int64 length;
      unsigned _int64 place;
#endif
      unsigned short block_number;
      unsigned char block_type;
      bool high;
   } FluxInversion;
#pragma pack(pop)

   FluxInversion* tape_array_ = nullptr;
   unsigned int nb_inversions_ = 0;

   // Internal helper functions
   unsigned int array_size_ = 0;
   void IncInversions ();

   // Motor is on ?
   bool motor_on_ = false;
   bool previous_motor_on_ = false;

   // Shift the start/stop of the motor.
   bool next_motor_state_ = false;
   int time_to_change_motor_state_ = 0;
   // SetMotorOn was called since the last tick : the delay counts from the call
   bool motor_request_fresh_ = false;

   // Play button pressed ?
   bool play_;

   // Record
   bool record_;
   bool start_record_ ;

   // Tape is inserted ?
   bool is_tape_inserted_ = false;

   // Current stat of reading
   unsigned int tape_position_ = 0;
   unsigned long long remaining_reversal_flux_ = 0;

   int frequency_ = 0;

   // Data format
   unsigned short pilot_pulse_ = 0;
   unsigned short pilot_length_ = 0;
   unsigned short zero_ = 0;
   unsigned short one_ = 0;

   // Counter
   unsigned long long counter_us_ = 0;

   std::string current_tape_;

   bool current_level_ = true;
   int current_block_type_ = 0;
   int current_block_ = 0;

   bool polarity_inversion_;

   unsigned int nb_samples_ = 0;
   double sample_rate_ = 0;

   int nb_sample_to_read_ = 0;
   double last_time_ = 0;
   int carry_ = 0;
   int oldcarry_ = 0;

   // Block data
   typedef struct
   {
      int block;
      char* description;
   }BlockList;

   IConfiguration * configuration_manager_;

   unsigned int nb_blocks_;
   unsigned int size_of_blocklist_;
   BlockList* block_list_;

   IDirectories* directories_ = nullptr;
   int load_progress_;
};

