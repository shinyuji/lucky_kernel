#include "patterns.h"
#include <logic/decoder.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <vector>
static void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
int main() {
    try {
        SamplePattern pattern; check(pattern_init(&pattern,"protocols")==0,"protocol pattern init");
        std::vector<std::uint8_t> samples(20000*60); pattern_fill(&pattern,0,samples.data(),samples.size());
        for (std::size_t chunk : {std::size_t(1),std::size_t(65537),std::size_t(1048576)}) {
            std::vector<logic::Event> rx,tx,spi,i2c;
            logic::UartConfig uart; uart.sampleRate=10000000; uart.baud=115200; uart.channel=0;
            logic::UartDecoder r(uart,[&](const auto &e){rx.push_back(e);});
            uart.channel=2; logic::UartDecoder t(uart,[&](const auto &e){tx.push_back(e);});
            logic::SpiConfig sc; sc.clock=3; sc.mosi=1; sc.miso=5; sc.cs=4;
            logic::SpiDecoder s(sc,[&](const auto &e){spi.push_back(e);});
            logic::I2cConfig ic; ic.sda=6; ic.scl=7;
            logic::I2cDecoder i(ic,[&](const auto &e){i2c.push_back(e);});
            for (std::size_t at=0;at<samples.size();at+=chunk) {
                auto n=std::min(chunk,samples.size()-at); auto data=samples.data()+at;
                r.feed(data,n); t.feed(data,n); s.feed(data,n); i.feed(data,n);
            }
            r.finish(); t.finish(); s.finish(); i.finish();
            check(rx.size()==180 && tx.size()==180,"UART character counts");
            for (std::size_t n=0;n<rx.size();++n) {
                check(rx[n].kind==logic::Kind::Data && rx[n].error==logic::Error::None && rx[n].value==unsigned("LK\n"[n%3]),"UART RX truth");
                check(tx[n].kind==logic::Kind::Data && tx[n].error==logic::Error::None && tx[n].value==unsigned("OK\n"[n%3]),"UART TX truth");
            }
            check(spi.size()==120,"SPI word counts");
            for (const auto &e:spi) check(e.kind==logic::Kind::Data && e.error==logic::Error::None &&
                ((e.channel==1 && e.value==0xa5) || (e.channel==5 && e.value==0x3c)),"SPI truth");
            check(i2c.size()==660,"I2C event count");
            for (unsigned n=0;n<60;++n) {
                const auto *e=i2c.data()+n*11;
                check(e[0].kind==logic::Kind::Start && e[5].kind==logic::Kind::RepeatedStart && e[10].kind==logic::Kind::Stop,"I2C boundaries");
                check(e[1].kind==logic::Kind::Address && e[1].value==0x50 && !e[1].read &&
                    e[6].kind==logic::Kind::Address && e[6].value==0x50 && e[6].read,"I2C address/direction");
                check(e[3].value==0x37 && e[8].value==0xc9 && e[9].kind==logic::Kind::Nack,"I2C data/NACK");
                for (unsigned j=0;j<11;++j) check(e[j].error==logic::Error::None,"I2C error");
            }
        }
        std::cout<<"Mock UART/SPI/I2C signals match existing decoders across arbitrary/1MiB boundaries\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
    return 0;
}
