#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace logic {
enum class Protocol { Uart, Spi, I2c };
enum class Kind { Data, Start, RepeatedStart, Stop, Address, Ack, Nack, Error };
enum class Error { None, Parity, Framing, Truncated, UnsupportedAddress };
// Half-open sample range [begin, end). channel identifies UART/SPI data or I2C SDA.
struct Event {
    Protocol protocol;
    Kind kind;
    std::uint64_t begin, end;
    std::uint32_t value = 0;
    unsigned bits = 0;
    int channel = -1;
    Error error = Error::None;
    bool read = false;
};
using Sink = std::function<void(const Event&)>;
enum class Parity { None, Even, Odd, Mark, Space };
struct UartConfig {
    unsigned channel = 0;
    std::uint64_t sampleRate = 10000000;
    unsigned baud = 115200, dataBits = 8;
    Parity parity = Parity::None;
    double stopBits = 1.0; // 1, 1.5, 2
    bool inverted = false;
};
struct SpiConfig {
    unsigned clock = 0;
    int mosi = 1, miso = -1, cs = -1;
    bool cpol = false, cpha = false, lsbFirst = false, csActiveHigh = false;
    unsigned wordBits = 8;
};
struct I2cConfig { unsigned scl = 0, sda = 1; };

// One instance per signal/group. Feed contiguous samples in order; no Qt dependency.
// Sink runs synchronously. Do not re-enter, mutate or throw from the sink.
// finish() ends a session, reports partial words; reset() starts a fresh session.
class UartDecoder {
public:
    UartDecoder(UartConfig config, Sink sink);
    void feed(const std::uint8_t* samples, std::size_t count);
    void finish();
    void reset(std::uint64_t firstSample = 0);
private:
    void sample(bool high);
    UartConfig c_; Sink sink_;
    std::uint64_t pos_ = 0, start_ = 0;
    double period_;
    bool previous_ = true, active_ = false, parityBad_ = false, framingBad_ = false;
    unsigned stage_ = 0; std::uint32_t value_ = 0;
};
class SpiDecoder {
public:
    SpiDecoder(SpiConfig config, Sink sink);
    void feed(const std::uint8_t* samples, std::size_t count);
    void finish();
    void reset(std::uint64_t firstSample = 0);
private:
    void partial();
    SpiConfig c_; Sink sink_;
    std::uint64_t pos_ = 0, start_ = 0;
    bool initialized_ = false, previousClock_ = false, previousActive_ = false;
    unsigned bits_ = 0; std::uint32_t mosi_ = 0, miso_ = 0;
};
class I2cDecoder {
public:
    I2cDecoder(I2cConfig config, Sink sink);
    void feed(const std::uint8_t* samples, std::size_t count);
    void finish();
    void reset(std::uint64_t firstSample = 0);
private:
    void partial();
    I2cConfig c_; Sink sink_;
    std::uint64_t pos_ = 0, start_ = 0;
    bool initialized_ = false, scl_ = true, sda_ = true, active_ = false;
    bool address_ = true, read_ = false, unsupported_ = false;
    unsigned bits_ = 0; std::uint32_t value_ = 0;
};
} // namespace logic
