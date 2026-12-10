#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Tape.h"

#include <cmath>
#include <vector>

// WAV recordings : the line output of a tape deck, or the square the PPI reads.

namespace
{

constexpr double kPi = 3.14159265358979323846;

// 8 bits mono WAV at 44.1 kHz from samples in [-1, 1]
std::vector<unsigned char> Wav(const std::vector<double>& samples)
{
   const unsigned int rate = 44100;
   const unsigned int size = static_cast<unsigned int>(samples.size());
   std::vector<unsigned char> wav = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                                      'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
                                      rate & 0xFF, (rate >> 8) & 0xFF, 0, 0, rate & 0xFF, (rate >> 8) & 0xFF, 0, 0,
                                      1, 0, 8, 0, 'd', 'a', 't', 'a',
                                      static_cast<unsigned char>(size), static_cast<unsigned char>(size >> 8),
                                      static_cast<unsigned char>(size >> 16), static_cast<unsigned char>(size >> 24) };
   for (double s : samples)
   {
      const long v = std::lround(128.0 + 127.0 * s);
      wav.push_back(static_cast<unsigned char>(v < 0 ? 0 : (v > 255 ? 255 : v)));
   }
   return wav;
}

// A 1 kHz square, edges on one sample
std::vector<double> Square(double seconds)
{
   std::vector<double> s(static_cast<size_t>(44100 * seconds));
   for (size_t i = 0; i < s.size(); ++i) s[i] = (std::fmod(i * 1000.0 / 44100.0, 1.0) < 0.5) ? 1.0 : -1.0;
   return s;
}

// A 1 kHz square through a tape deck : low pass (one pole at 2 kHz), as a deck rounds the edges
std::vector<double> DeckSignal(double seconds)
{
   std::vector<double> s = Square(seconds);
   const double a = std::exp(-2.0 * kPi * 2000.0 / 44100.0);
   double y = 0.0;
   for (double& v : s) { y = a * y + (1.0 - a) * v; v = y; }
   return s;
}

double Ratio(const std::vector<double>& samples)
{
   CTape::SignalShape shape(44100.0);
   for (double v : samples) shape.Add(v);
   return shape.TransitionRatio();
}

}  // namespace

TEST(TapeWav, SquareAndDeckSignalsAreToldApart)
{
   EXPECT_LT(Ratio(Square(2.0)), CTape::kSquareThreshold);
   EXPECT_GT(Ratio(DeckSignal(2.0)), CTape::kSquareThreshold);

   // Silences do not count : a square with long silences is still a square
   std::vector<double> with_silence(44100 * 3, 0.0);
   const std::vector<double> square = Square(1.0);
   std::copy(square.begin(), square.end(), with_silence.begin() + 44100);
   EXPECT_LT(Ratio(with_silence), CTape::kSquareThreshold);
}

TEST(TapeWav, TheFirstMinuteIsRead)
{
   // 70 s of a 1 kHz square : the samples are converted by 60 s buffers, the first one included
   const std::vector<unsigned char> wav = Wav(Square(70.0));
   CTape tape;
   CTape::SetWavInput(CTape::WavInput::Ppi);
   ASSERT_EQ(0, tape.InsertTape(const_cast<unsigned char*>(wav.data()), static_cast<unsigned int>(wav.size())));
   CTape::SetWavInput(CTape::WavInput::Auto);

   // Two edges per period : 140000, give or take the first and the last
   EXPECT_NEAR(140000.0, static_cast<double>(tape.GetNbInversions()), 4.0);
   // Each half period lasts 500 us (2000 ticks at 4 MHz), within a sample (91 ticks)
   CTape::DebugFlux flux;
   ASSERT_TRUE(tape.GetFlux(1000, flux));
   EXPECT_NEAR(2000.0, static_cast<double>(flux.length), 91.0);
}
