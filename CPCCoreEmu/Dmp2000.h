#pragma once

#include "IPrinterDevice.h"

#include <string>
#include <vector>

// Amstrad DMP 2000 : 9 pins dot matrix printer, Epson compatible command set (ESC/P of the FX-80 era).
//
// The printer takes a byte on the falling edge of /STROBE (the CPC pulls it low with bit 7 of its latch) and decodes
// it at once : BUSY stays low (the printing time is not modelled, the CPC never waits).
//
// Two outputs, as the user chooses :
// - Text() : the content. Printable characters, line feeds and form feeds ; the control codes and the graphics are
//   dropped, overprinted characters (bold by a second pass) are kept once.
// - Pdf() : the rendering of the printed pages. Characters in Courier at the position, pitch and style the
//   commands give (pica, elite, condensed, double width, bold, italic, underline, super / subscript), graphics as
//   dots (ESC K, L, Y, Z, *).
//
// Paper : continuous, 8.5 x 11 inches, 80 columns at 10 cpi from the left margin, 6 lines per inch.
class Dmp2000 : public IPrinterDevice
{
public:
   // A printed character, positions in inches from the top left corner of the printable area
   struct Glyph
   {
      double x;
      double y;            // top of the character cell
      double width;        // advance (pitch, double width included)
      double height;       // 1 : normal, 2/3 : super / subscript
      char c;
      unsigned char style; // kBold, kItalic, kUnderline
   };
   struct Dot
   {
      double x;
      double y;
   };
   struct Page
   {
      std::vector<Glyph> glyphs;
      std::vector<Dot> dots;
   };

   static constexpr unsigned char kBold = 0x01;
   static constexpr unsigned char kItalic = 0x02;
   static constexpr unsigned char kUnderline = 0x04;

   static constexpr double kPageLength = 11.0;
   static constexpr double kPageWidth = 8.5;
   static constexpr double kPrintableWidth = 8.0;
   static constexpr double kLeftEdge = 0.25;   // printable area from the left edge of the paper

   Dmp2000();

   const char* Id() const override { return "dmp2000"; }
   const char* Name() const override { return "Amstrad DMP 2000"; }
   const char* Description() const override { return "9 pin dot matrix printer (ESC/P) : the output as text or PDF"; }
   // Settings : the DIP switch of the line feed (AutoLineFeed)
   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;

   void Plugged(PrinterPort* port) override;
   void PowerOn() override;
   void Pins(unsigned char data, bool strobe) override;
   void SyncPins(unsigned char /*data*/, bool strobe) override { strobe_ = strobe; }

   // DIP switch : a line feed after each carriage return
   void SetAutoLineFeed(bool on) { auto_line_feed_ = on; }
   bool AutoLineFeed() const { return auto_line_feed_; }

   // A byte as the printer receives it (on the /STROBE edge)
   void Receive(unsigned char byte);

   // Outputs. Text() and the pages hold everything printed since the last Clear().
   std::string Text() const;
   const std::vector<Page>& Pages() const { return pages_; }
   std::string Pdf() const;
   bool HasOutput() const;
   void Clear();

   // Head position (inches), for tests and debug
   double HeadX() const { return x_; }
   double HeadY() const { return y_; }

protected:
   void Initialize();
   void Execute(unsigned char byte);
   void Escape(unsigned char command);
   void PrintCharacter(char c);
   void PrintColumn(unsigned char pins);
   void CarriageReturn();
   // text_line : a line of the text output ends (LF, VT) ; a fine feed (ESC J) only ends a line holding text
   void LineFeed(double distance, bool text_line = true);
   void FormFeed();
   void NewPage();
   void FlushTextLine();
   double CharacterWidth() const;

   // Control code being received
   enum class Parse
   {
      Normal,
      Escape,         // after ESC
      Parameters,     // a fixed number of parameter bytes
      Graphics,       // the data bytes of a bit image
      UntilNul,       // ESC D / ESC B : tab stops until NUL
   };
   Parse parse_;
   unsigned char command_;
   unsigned char params_[4];
   int nb_params_;
   int params_expected_;
   int graphics_left_;
   double graphics_step_;       // inches between two columns
   int graphics_bytes_per_column_;
   int graphics_byte_index_;

   // Printer state
   bool strobe_;
   bool auto_line_feed_;
   double x_;
   double y_;
   double line_spacing_;
   double left_margin_;         // inches
   double right_margin_;        // inches
   bool elite_;
   bool condensed_;
   bool double_width_;
   bool double_width_line_;     // SO : until the end of the line
   bool bold_;
   bool double_strike_;
   bool italic_;
   bool underline_;
   int script_;                 // 0 : normal, 1 : superscript, 2 : subscript
   double tabs_[32];
   int nb_tabs_;

   // Outputs
   std::vector<Page> pages_;
   std::string text_;
   std::string text_line_;
   int text_column_;
   bool text_page_used_;
};
