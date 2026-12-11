#include "stdafx.h"
#include "Dmp2000.h"
#include "PrinterPort.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr double kPica = 1.0 / 10.0;
constexpr double kElite = 1.0 / 12.0;
constexpr double kCondensed = 1.0 / 17.16;
constexpr double kPinPitch = 1.0 / 72.0;     // vertical distance between two pins
constexpr double kCellHeight = 9.0 / 72.0;    // the 9 pins
constexpr int kStyleDoubleWidth = 0x08;

// Number of parameter bytes after ESC <command> (graphics data and lists apart)
int EscapeParameters(unsigned char command)
{
   switch (command)
   {
   case '-': case 'W': case 'S': case '3': case 'A': case 'J': case 'C': case 'N': case 'Q': case 'l':
   case 'R': case '!': case 'x': case 'p': case 'U': case 's': case 'i': case 'j': case 'k': case 'a':
   case '/': case '%': case 'r': case 't': case 'I':
      return 1;
   case 'K': case 'L': case 'Y': case 'Z': case '?': case 'e': case 'f':
      return 2;
   case '*': case '^': case ':':
      return 3;
   default:
      return 0;
   }
}

// Decimal number for the PDF, whatever the C locale of the host (no comma)
void PutNumber(std::string& out, double value)
{
   long long hundredths = std::llround(value * 100.0);
   if (hundredths < 0)
   {
      out += '-';
      hundredths = -hundredths;
   }
   char buffer[32];
   snprintf(buffer, sizeof(buffer), "%lld.%02lld", hundredths / 100, hundredths % 100);
   out += buffer;
}
}

Dmp2000::Dmp2000() : strobe_(false), auto_line_feed_(false)
{
   Initialize();
   x_ = left_margin_;
   y_ = 0;
   text_column_ = 0;
   text_page_used_ = false;
}

void Dmp2000::Plugged(PrinterPort* port)
{
   IPrinterDevice::Plugged(port);
   // No edge on the cable being plugged : the printer starts from the level it finds
   strobe_ = port->StrobeActive();
}

void Dmp2000::PowerOn()
{
   Initialize();
   CarriageReturn();
   // A new sheet : the paper is set at the top of form
   if (!pages_.empty() && (!pages_.back().glyphs.empty() || !pages_.back().dots.empty()))
      NewPage();
   y_ = 0;
}

void Dmp2000::Initialize()
{
   parse_ = Parse::Normal;
   nb_params_ = params_expected_ = 0;
   graphics_left_ = 0;
   graphics_step_ = 1.0 / 60.0;
   graphics_bytes_per_column_ = 1;
   graphics_byte_index_ = 0;

   line_spacing_ = 1.0 / 6.0;
   left_margin_ = 0;
   right_margin_ = kPrintableWidth;
   elite_ = condensed_ = double_width_ = double_width_line_ = false;
   bold_ = double_strike_ = italic_ = underline_ = false;
   script_ = 0;

   // Horizontal tabs every 8 characters
   nb_tabs_ = 0;
   for (int i = 1; i < 32 && i * 8 * kPica < kPrintableWidth; i++)
      tabs_[nb_tabs_++] = i * 8 * kPica;
}

void Dmp2000::Pins(unsigned char data, bool strobe)
{
   // The printer latches the data pins on the falling edge of /STROBE
   if (strobe && !strobe_)
      Receive(data);
   strobe_ = strobe;
}

double Dmp2000::CharacterWidth() const
{
   double width = elite_ ? kElite : (condensed_ ? kCondensed : kPica);
   if (double_width_ || double_width_line_)
      width *= 2;
   return width;
}

void Dmp2000::Receive(unsigned char byte)
{
   switch (parse_)
   {
   case Parse::Normal:
      Execute(byte);
      break;

   case Parse::Escape:
      command_ = byte;
      nb_params_ = 0;
      params_expected_ = EscapeParameters(byte);
      if (byte == 'D' || byte == 'B')
      {
         parse_ = Parse::UntilNul;
         if (byte == 'D') nb_tabs_ = 0;
      }
      else if (params_expected_ == 0)
      {
         parse_ = Parse::Normal;
         Escape(byte);
      }
      else
      {
         parse_ = Parse::Parameters;
      }
      break;

   case Parse::Parameters:
      params_[nb_params_++] = byte;
      // ESC C 0 n : page length in inches, one more byte
      if (command_ == 'C' && nb_params_ == 1 && byte == 0)
         params_expected_ = 2;
      if (nb_params_ == params_expected_)
      {
         parse_ = Parse::Normal;
         Escape(command_);
      }
      break;

   case Parse::Graphics:
      if (graphics_bytes_per_column_ == 1)
      {
         PrintColumn(byte);
         x_ += graphics_step_;
      }
      else
      {
         // ESC ^ : two bytes a column, pins 1-8 then pin 9 in bit 7
         if (graphics_byte_index_ == 0)
         {
            PrintColumn(byte);
            graphics_byte_index_ = 1;
         }
         else
         {
            if ((byte & 0x80) && x_ <= right_margin_)
               pages_.back().dots.push_back({ x_, y_ + 8 * kPinPitch });
            graphics_byte_index_ = 0;
            x_ += graphics_step_;
         }
      }
      if (graphics_byte_index_ == 0 && --graphics_left_ <= 0)
         parse_ = Parse::Normal;
      break;

   case Parse::UntilNul:
      // ESC D : tab stops in columns of the current pitch, ascending ; NUL or a lower column ends the list.
      // ESC B (vertical tabs) : read and ignored.
      if (byte == 0)
      {
         parse_ = Parse::Normal;
      }
      else if (command_ == 'D')
      {
         const double position = byte * CharacterWidth();
         if (nb_tabs_ > 0 && position <= tabs_[nb_tabs_ - 1])
            parse_ = Parse::Normal;
         else if (nb_tabs_ < 32)
            tabs_[nb_tabs_++] = position;
      }
      break;
   }
}

void Dmp2000::Execute(unsigned char byte)
{
   switch (byte)
   {
   case 0x08:   // BS
      if (x_ - CharacterWidth() >= left_margin_)
      {
         x_ -= CharacterWidth();
         if (text_column_ > 0) --text_column_;
      }
      break;
   case 0x09:   // HT
      for (int i = 0; i < nb_tabs_; i++)
      {
         if (left_margin_ + tabs_[i] > x_ + 1e-9)
         {
            x_ = left_margin_ + tabs_[i];
            text_column_ = static_cast<int>(std::lround(tabs_[i] / CharacterWidth()));
            break;
         }
      }
      break;
   case 0x0A:   // LF
   case 0x0B:   // VT (no vertical tab set : a line feed)
      LineFeed(line_spacing_);
      break;
   case 0x0C:   // FF
      FormFeed();
      break;
   case 0x0D:   // CR
      CarriageReturn();
      if (auto_line_feed_)
         LineFeed(line_spacing_);
      break;
   case 0x0E:   // SO : double width up to the end of the line
      double_width_line_ = true;
      break;
   case 0x0F:   // SI : condensed
      condensed_ = true;
      break;
   case 0x12:   // DC2 : condensed off
      condensed_ = false;
      break;
   case 0x14:   // DC4 : SO off
      double_width_line_ = false;
      break;
   case 0x1B:   // ESC
      parse_ = Parse::Escape;
      break;
   default:
      if (byte >= 0x20 && byte < 0x7F)
         PrintCharacter(static_cast<char>(byte));
      // BEL, DC1, DC3, CAN, DEL and the other codes : nothing printed
      break;
   }
}

void Dmp2000::Escape(unsigned char command)
{
   const unsigned char n = params_[0];
   const bool on = (n & 0x01) != 0;   // '0' / '1' or 0 / 1
   switch (command)
   {
   case '@': Initialize(); break;
   case 'E': bold_ = true; break;
   case 'F': bold_ = false; break;
   case 'G': double_strike_ = true; break;
   case 'H': double_strike_ = false; break;
   case '4': italic_ = true; break;
   case '5': italic_ = false; break;
   case 'M': elite_ = true; break;
   case 'P': elite_ = false; break;
   case '-': underline_ = on; break;
   case 'W': double_width_ = on; break;
   case 'S': script_ = on ? 2 : 1; break;
   case 'T': script_ = 0; break;
   case '0': line_spacing_ = 1.0 / 8.0; break;
   case '1': line_spacing_ = 7.0 / 72.0; break;
   case '2': line_spacing_ = 1.0 / 6.0; break;
   case '3': line_spacing_ = n / 216.0; break;
   case 'A': line_spacing_ = n / 72.0; break;
   case 'J': LineFeed(n / 216.0, false); break;
   case 'j': y_ = (y_ > n / 216.0) ? y_ - n / 216.0 : 0; break;
   case 'Q': right_margin_ = std::fmin(n * CharacterWidth(), kPrintableWidth); break;
   case 'l': left_margin_ = std::fmin(n * CharacterWidth(), kPrintableWidth); break;
   case '!':
      elite_ = (n & 0x01) != 0;
      condensed_ = (n & 0x04) != 0;
      bold_ = (n & 0x08) != 0;
      double_strike_ = (n & 0x10) != 0;
      double_width_ = (n & 0x20) != 0;
      italic_ = (n & 0x40) != 0;
      underline_ = (n & 0x80) != 0;
      break;

   case 'K': case 'L': case 'Y': case 'Z': case '*': case '^':
   {
      // Bit image : density, then the number of columns
      static const double kDensity[8] = { 60, 120, 120, 240, 80, 72, 90, 144 };
      double density = 60;
      int count;
      if (command == '*' || command == '^')
      {
         density = kDensity[params_[0] & 0x07];
         count = params_[1] | (params_[2] << 8);
      }
      else
      {
         density = (command == 'K') ? 60 : (command == 'Z') ? 240 : 120;
         count = params_[0] | (params_[1] << 8);
      }
      graphics_step_ = 1.0 / density;
      graphics_bytes_per_column_ = (command == '^') ? 2 : 1;
      graphics_byte_index_ = 0;
      graphics_left_ = count;
      if (count > 0)
         parse_ = Parse::Graphics;
      break;
   }

   default:
      // Page length, perforation skip, character sets, NLQ, proportional, speed... : nothing on the rendering
      break;
   }
}

void Dmp2000::PrintCharacter(char c)
{
   double width = CharacterWidth();
   if (x_ + width > right_margin_ + 1e-9)
   {
      // Past the right margin : the printer goes to the next line
      CarriageReturn();
      LineFeed(line_spacing_);
   }
   if (pages_.empty())
      pages_.emplace_back();

   unsigned char style = 0;
   if (bold_ || double_strike_) style |= kBold;
   if (italic_) style |= kItalic;
   if (underline_) style |= kUnderline;
   if (double_width_ || double_width_line_) style |= kStyleDoubleWidth;

   Glyph glyph;
   glyph.x = x_;
   glyph.y = y_ + ((script_ == 2) ? kCellHeight / 3 : 0);
   glyph.width = width;
   glyph.height = (script_ != 0) ? 2.0 / 3.0 : 1.0;
   glyph.c = c;
   glyph.style = style;
   pages_.back().glyphs.push_back(glyph);
   text_page_used_ = true;

   // Text : one place a character, a second pass over a character keeps it
   if (static_cast<int>(text_line_.size()) <= text_column_)
      text_line_.resize(text_column_ + 1, ' ');
   if (text_line_[text_column_] == ' ')
      text_line_[text_column_] = c;
   ++text_column_;

   x_ += width;
}

void Dmp2000::PrintColumn(unsigned char pins)
{
   if (x_ > right_margin_)
      return;
   if (pages_.empty())
      pages_.emplace_back();
   text_page_used_ = true;
   for (int pin = 0; pin < 8; pin++)
   {
      if (pins & (0x80 >> pin))
         pages_.back().dots.push_back({ x_, y_ + pin * kPinPitch });
   }
}

void Dmp2000::CarriageReturn()
{
   x_ = left_margin_;
   text_column_ = 0;
}

void Dmp2000::LineFeed(double distance, bool text_line)
{
   if (text_line || !text_line_.empty())
      FlushTextLine();
   double_width_line_ = false;
   y_ += distance;
   if (y_ + kCellHeight > kPageLength)
   {
      // Continuous paper : the next sheet
      NewPage();
   }
}

void Dmp2000::FormFeed()
{
   if (!text_line_.empty())
      FlushTextLine();
   text_ += '\f';
   CarriageReturn();
   NewPage();
}

void Dmp2000::NewPage()
{
   if (pages_.empty())
      pages_.emplace_back();
   pages_.emplace_back();
   y_ = 0;
}

void Dmp2000::FlushTextLine()
{
   size_t end = text_line_.find_last_not_of(' ');
   text_ += (end == std::string::npos) ? std::string() : text_line_.substr(0, end + 1);
   text_ += '\n';
   text_line_.clear();
}

std::string Dmp2000::Text() const
{
   size_t end = text_line_.find_last_not_of(' ');
   return text_ + ((end == std::string::npos) ? std::string() : text_line_.substr(0, end + 1));
}

bool Dmp2000::HasOutput() const
{
   return text_page_used_ || !text_.empty() || !text_line_.empty();
}

void Dmp2000::Clear()
{
   pages_.clear();
   text_.clear();
   text_line_.clear();
   text_page_used_ = false;
   y_ = 0;
   CarriageReturn();
}

std::string Dmp2000::Pdf() const
{
   // Last pages left empty by a form feed are not printed
   std::vector<const Page*> pages;
   for (const Page& page : pages_)
      pages.push_back(&page);
   while (!pages.empty() && pages.back()->glyphs.empty() && pages.back()->dots.empty())
      pages.pop_back();
   static const Page kBlank;
   if (pages.empty())
      pages.push_back(&kBlank);

   std::string pdf = "%PDF-1.4\n";
   std::vector<size_t> offsets;
   auto begin_object = [&](size_t number) {
      offsets.resize(number + 1);
      offsets[number] = pdf.size();
      pdf += std::to_string(number) + " 0 obj\n";
   };

   // 1 : catalog, 2 : page tree, 3-6 : fonts, then a page and its content for each page
   const size_t nb_pages = pages.size();
   begin_object(1);
   pdf += "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";
   begin_object(2);
   pdf += "<< /Type /Pages /Count " + std::to_string(nb_pages) + " /Kids [";
   for (size_t i = 0; i < nb_pages; i++)
      pdf += " " + std::to_string(7 + 2 * i) + " 0 R";
   pdf += " ] >>\nendobj\n";
   static const char* kFonts[4] = { "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique" };
   for (int f = 0; f < 4; f++)
   {
      begin_object(3 + f);
      pdf += std::string("<< /Type /Font /Subtype /Type1 /BaseFont /") + kFonts[f] + " /Encoding /WinAnsiEncoding >>\nendobj\n";
   }

   for (size_t i = 0; i < nb_pages; i++)
   {
      const Page& page = *pages[i];
      std::string content;

      // Dots : 1/72 inch, the diameter of a pin
      if (!page.dots.empty())
      {
         content += "0 g\n";
         for (const Dot& dot : page.dots)
         {
            PutNumber(content, (kLeftEdge + dot.x) * 72.0);
            content += ' ';
            PutNumber(content, (kPageLength - dot.y - kPinPitch) * 72.0);
            content += " 0.9 0.9 re\n";
         }
         content += "f\n";
      }

      // Characters : Courier is 0.6 em wide, the size gives the pitch ; 7 pins above the baseline
      std::string underlines;
      if (!page.glyphs.empty())
      {
         content += "BT\n";
         for (const Glyph& glyph : page.glyphs)
         {
            const bool double_width = (glyph.style & kStyleDoubleWidth) != 0;
            const double pitch = double_width ? glyph.width / 2 : glyph.width;
            const double size = pitch / 0.6 * 72.0 * glyph.height;
            const int font = ((glyph.style & kBold) ? 1 : 0) + ((glyph.style & kItalic) ? 2 : 0);
            const double x = (kLeftEdge + glyph.x) * 72.0;
            const double baseline = (kPageLength - glyph.y) * 72.0 - 7.0 * glyph.height;

            content += "/F" + std::to_string(font + 1) + ' ';
            PutNumber(content, size);
            content += double_width ? " Tf 200 Tz " : " Tf 100 Tz ";
            content += "1 0 0 1 ";
            PutNumber(content, x);
            content += ' ';
            PutNumber(content, baseline);
            content += " Tm (";
            if (glyph.c == '(' || glyph.c == ')' || glyph.c == '\\')
               content += '\\';
            content += glyph.c;
            content += ") Tj\n";

            if (glyph.style & kUnderline)
            {
               PutNumber(underlines, x);
               underlines += ' ';
               PutNumber(underlines, baseline - 1.5);
               underlines += " m ";
               PutNumber(underlines, x + glyph.width * 72.0);
               underlines += ' ';
               PutNumber(underlines, baseline - 1.5);
               underlines += " l\n";
            }
         }
         content += "ET\n";
      }
      if (!underlines.empty())
         content += "0.6 w\n" + underlines + "S\n";

      begin_object(7 + 2 * i);
      pdf += "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R /F2 4 0 R "
             "/F3 5 0 R /F4 6 0 R >> >> /Contents " + std::to_string(8 + 2 * i) + " 0 R >>\nendobj\n";
      begin_object(8 + 2 * i);
      pdf += "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream\nendobj\n";
   }

   const size_t xref = pdf.size();
   const size_t nb_objects = offsets.size();
   pdf += "xref\n0 " + std::to_string(nb_objects) + "\n0000000000 65535 f \n";
   for (size_t i = 1; i < nb_objects; i++)
   {
      char entry[24];
      snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offsets[i]);
      pdf += entry;
   }
   pdf += "trailer\n<< /Size " + std::to_string(nb_objects) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
   return pdf;
}

///////////////////////////////////////////////////
// Settings : the DIP switch of the line feed

namespace
{
   const IDevice::Setting kDmpSettings[] = {
      { "AutoLineFeed", "Line feed after each carriage return", IDevice::Setting::Type::Bool, "0",
        "DIP switch : on, a carriage return also feeds the paper (for programs that only send CR)", 0, 1, nullptr, nullptr },
   };
}

int Dmp2000::Settings(const Setting** settings) const
{
   *settings = kDmpSettings;
   return static_cast<int>(sizeof kDmpSettings / sizeof kDmpSettings[0]);
}

std::string Dmp2000::GetSetting(const std::string& key) const
{
   if (key == "AutoLineFeed") return auto_line_feed_ ? "1" : "0";
   return std::string();
}

bool Dmp2000::SetSetting(const std::string& key, const std::string& value)
{
   if (key != "AutoLineFeed" || (value != "0" && value != "1"))
      return false;
   auto_line_feed_ = (value == "1");
   return true;
}
