#include "logic/decoder.h"
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace logic {
namespace {
bool bit(std::uint8_t sample, unsigned channel) { return (sample & (1u << channel)) != 0; }
void channel(int ch) { if (ch < 0 || ch > 7) throw std::invalid_argument("channel must be CH0..CH7"); }
void input(const std::uint8_t* p, std::size_t n, std::uint64_t pos) {
    if (!p && n) throw std::invalid_argument("null samples");
    if (n > std::numeric_limits<std::uint64_t>::max() - pos) throw std::overflow_error("sample position overflow");
}
void sinkCheck(const Sink& s) { if (!s) throw std::invalid_argument("sink is required"); }
}
UartDecoder::UartDecoder(UartConfig c, Sink s) : c_(c), sink_(std::move(s)) {
    channel(c.channel); sinkCheck(sink_);
    if (!c.baud || c.sampleRate / c.baud < 4 || c.dataBits < 5 || c.dataBits > 9 ||
        (c.stopBits != 1 && c.stopBits != 1.5 && c.stopBits != 2))
        throw std::invalid_argument("invalid UART settings (minimum 4 samples/bit)");
    period_ = static_cast<double>(c.sampleRate) / c.baud;
}
void UartDecoder::reset(std::uint64_t first) {
    pos_ = first; previous_ = true; active_ = false; stage_ = value_ = 0;
    parityBad_ = framingBad_ = false;
}
void UartDecoder::sample(bool high) {
    const unsigned parity = c_.parity != Parity::None;
    const double stopStart = 1.0 + c_.dataBits + parity;
    if (active_) {
        const double elapsed = static_cast<double>(pos_ - start_);
        const double end = (stopStart + c_.stopBits) * period_;
        // Edge detection quantizes each start to a sample. With a fractional bit
        // period (or a slightly faster transmitter), the next start can arrive
        // before this nominal end. Once the final stop center was sampled HIGH,
        // close the previous word on that edge and reuse it as the next start.
        const double lastStopCenter = (stopStart + c_.stopBits - 0.5) * period_;
        const bool nextStart = previous_ && !high && elapsed - 1.0 >= lastStopCenter;
        if (elapsed >= end || nextStart) {
            sink_({Protocol::Uart, Kind::Data, start_, pos_, value_, c_.dataBits,
                   static_cast<int>(c_.channel), framingBad_ ? Error::Framing : parityBad_ ? Error::Parity : Error::None});
            active_ = false;
        } else {
            if (elapsed >= (stage_ + 0.5) * period_ && stage_ <= c_.dataBits + parity) {
                if (stage_ == 0) {
                    if (high) active_ = false; // reject a short false start
                } else if (stage_ <= c_.dataBits) {
                    if (high) value_ |= 1u << (stage_ - 1);
                } else {
                    unsigned ones = 0;
                    for (unsigned i = 0; i < c_.dataBits; ++i) ones += (value_ >> i) & 1u;
                    bool expected = c_.parity == Parity::Mark ||
                        (c_.parity == Parity::Even && (ones & 1u)) ||
                        (c_.parity == Parity::Odd && !(ones & 1u));
                    parityBad_ = high != expected;
                }
                ++stage_;
            }
            // Check the stop interval from its first center through its final sample.
            if (elapsed >= (stopStart + 0.5) * period_ && !high) framingBad_ = true;
        }
    }
    if (!active_ && previous_ && !high) {
        active_ = true; start_ = pos_; stage_ = value_ = 0;
        parityBad_ = framingBad_ = false;
    }
    previous_ = high;
}
void UartDecoder::feed(const std::uint8_t* p, std::size_t n) {
    input(p, n, pos_);
    for (std::size_t i = 0; i < n; ++i, ++pos_) sample(bit(p[i], c_.channel) != c_.inverted);
}
void UartDecoder::finish() {
    if (active_) {
        const double duration = (1.0 + c_.dataBits + (c_.parity != Parity::None) + c_.stopBits) * period_;
        const bool complete = static_cast<double>(pos_ - start_) >= duration;
        sink_({Protocol::Uart, complete ? Kind::Data : Kind::Error, start_, pos_, value_, c_.dataBits,
               static_cast<int>(c_.channel), complete ? (framingBad_ ? Error::Framing : parityBad_ ? Error::Parity : Error::None) : Error::Truncated});
        active_ = false;
    }
}

SpiDecoder::SpiDecoder(SpiConfig c, Sink s) : c_(c), sink_(std::move(s)) {
    channel(c.clock); sinkCheck(sink_);
    if (!c.wordBits || c.wordBits > 32 || (c.mosi == -1 && c.miso == -1)) throw std::invalid_argument("invalid SPI word/data channels");
    int seen = 1 << c.clock;
    for (int ch : {c.mosi, c.miso, c.cs}) {
        if (ch == -1) continue;
        channel(ch);
        if (seen & (1 << ch)) throw std::invalid_argument("duplicate SPI channels");
        seen |= 1 << ch;
    }
}
void SpiDecoder::reset(std::uint64_t first) {
    pos_ = first; initialized_ = false; bits_ = mosi_ = miso_ = 0;
}
void SpiDecoder::partial() {
    if (bits_) for (int ch : {c_.mosi, c_.miso}) if (ch >= 0)
        sink_({Protocol::Spi, Kind::Error, start_, pos_, ch == c_.mosi ? mosi_ : miso_, bits_, ch, Error::Truncated});
    bits_ = mosi_ = miso_ = 0;
}
void SpiDecoder::feed(const std::uint8_t* p, std::size_t n) {
    input(p, n, pos_);
    for (std::size_t i = 0; i < n; ++i, ++pos_) {
        bool clk = bit(p[i], c_.clock);
        bool active = c_.cs < 0 || bit(p[i], c_.cs) == c_.csActiveHigh;
        if (!initialized_) { previousClock_ = clk; previousActive_ = active; initialized_ = true; continue; }
        if (!active && previousActive_) partial();
        if (active && previousActive_ && clk != previousClock_ &&
            ((clk != c_.cpol) != c_.cpha)) {
            if (!bits_) start_ = pos_;
            const unsigned shift = c_.lsbFirst ? bits_ : c_.wordBits - 1 - bits_;
            if (c_.mosi >= 0 && bit(p[i], c_.mosi)) mosi_ |= 1u << shift;
            if (c_.miso >= 0 && bit(p[i], c_.miso)) miso_ |= 1u << shift;
            if (++bits_ == c_.wordBits) {
                for (int ch : {c_.mosi, c_.miso}) if (ch >= 0)
                    sink_({Protocol::Spi, Kind::Data, start_, pos_ + 1, ch == c_.mosi ? mosi_ : miso_, bits_, ch});
                bits_ = mosi_ = miso_ = 0;
            }
        }
        previousClock_ = clk; previousActive_ = active;
    }
}
void SpiDecoder::finish() { partial(); }

I2cDecoder::I2cDecoder(I2cConfig c, Sink s) : c_(c), sink_(std::move(s)) {
    channel(c.scl); channel(c.sda); sinkCheck(sink_);
    if (c.scl == c.sda) throw std::invalid_argument("duplicate I2C channels");
}
void I2cDecoder::reset(std::uint64_t first) {
    pos_ = first; initialized_ = active_ = read_ = unsupported_ = false;
    address_ = true; bits_ = value_ = 0;
}
void I2cDecoder::partial() {
    if (bits_) sink_({Protocol::I2c, Kind::Error, start_, pos_, value_, bits_, static_cast<int>(c_.sda), Error::Truncated, read_});
    bits_ = value_ = 0;
}
void I2cDecoder::feed(const std::uint8_t* p, std::size_t n) {
    input(p, n, pos_);
    for (std::size_t i = 0; i < n; ++i, ++pos_) {
        bool scl = bit(p[i], c_.scl), sda = bit(p[i], c_.sda);
        if (!initialized_) { scl_ = scl; sda_ = sda; initialized_ = true; continue; }
        if (scl && scl_ && sda != sda_) {
            // A setup clock for STOP/repeated START may have looked like one data bit.
            if (bits_ > 1) partial(); else bits_ = value_ = 0;
            if (!sda) {
                sink_({Protocol::I2c, active_ ? Kind::RepeatedStart : Kind::Start, pos_, pos_ + 1, 0, 0, static_cast<int>(c_.sda)});
                active_ = true; address_ = true; read_ = unsupported_ = false;
            } else if (active_) {
                sink_({Protocol::I2c, Kind::Stop, pos_, pos_ + 1, 0, 0, static_cast<int>(c_.sda)});
                active_ = false;
            }
        } else if (active_ && !scl_ && scl) {
            if (bits_ < 8) {
                if (!bits_) start_ = pos_;
                value_ = (value_ << 1) | static_cast<unsigned>(sda); ++bits_;
                if (bits_ == 8) {
                    if (address_) {
                        read_ = (value_ & 1u) != 0;
                        unsupported_ = (value_ & 0xf8u) == 0xf0u;
                    }
                    sink_({Protocol::I2c, unsupported_ ? Kind::Error : address_ ? Kind::Address : Kind::Data,
                           start_, pos_ + 1, address_ ? value_ >> 1 : value_, address_ ? 7u : 8u,
                           static_cast<int>(c_.sda), unsupported_ ? Error::UnsupportedAddress : Error::None, read_});
                }
            } else {
                sink_({Protocol::I2c, sda ? Kind::Nack : Kind::Ack, pos_, pos_ + 1, static_cast<unsigned>(sda), 1, static_cast<int>(c_.sda), Error::None, read_});
                bits_ = value_ = 0; address_ = false;
            }
        }
        scl_ = scl; sda_ = sda;
    }
}
void I2cDecoder::finish() { partial(); active_ = false; }
} // namespace logic
