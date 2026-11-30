#include "patterns.h"
#include <errno.h>
#include <stdbool.h>
#include <string.h>
static bool uart_level(unsigned t, unsigned start, const char *text) {
    if (t<start) return true;
    unsigned character=(t-start)/1000, local=(t-start)%1000;
    if (character>=strlen(text)) return true;
    unsigned bit=local*115200U/10000000U;
    if (bit==0) return false;
    if (bit<=8) return ((unsigned char)text[character]>>(bit-1))&1U;
    return true;
}
static void i2c_hold(uint8_t *levels, unsigned *count, uint8_t value) { levels[(*count)++]=value; }
static void i2c_byte(uint8_t *levels, unsigned *count, uint8_t value, bool nack) {
    for (int bit=7;bit>=0;--bit) {
        uint8_t sda=(uint8_t)((value>>bit)&1);
        i2c_hold(levels,count,sda); i2c_hold(levels,count,sda|2); i2c_hold(levels,count,sda);
    }
    i2c_hold(levels,count,nack?1:0); i2c_hold(levels,count,nack?3:2); i2c_hold(levels,count,nack?1:0);
}
int pattern_init(SamplePattern *p, const char *name) {
    if (!strcmp(name,"counter8")) {
        p->length=256; for (unsigned i=0;i<256;++i) p->bytes[i]=(uint8_t)i; return 0;
    }
    if (strcmp(name,"protocols")) return -EINVAL;
    uint8_t levels[128]; unsigned count=0;
    i2c_hold(levels,&count,3); i2c_hold(levels,&count,2); // START
    i2c_byte(levels,&count,0xa0,false); i2c_byte(levels,&count,0x37,false);
    i2c_hold(levels,&count,1); i2c_hold(levels,&count,3); i2c_hold(levels,&count,2); // repeated START
    i2c_byte(levels,&count,0xa1,false); i2c_byte(levels,&count,0xc9,true);
    i2c_hold(levels,&count,0); i2c_hold(levels,&count,2); i2c_hold(levels,&count,3); // STOP
    p->length=20000;
    for (unsigned t=0;t<p->length;++t) {
        uint8_t value=0;
        if (uart_level(t,512,"LK\n")) value|=1U<<0;
        if (uart_level(t,4512,"OK\n")) value|=1U<<2;
        bool cs=t>=8500 && t<9500;
        if (!cs) value|=1U<<4;
        if (t>=8600 && t<9400) {
            unsigned bit=(t-8600)/100, phase=(t-8600)%100;
            if (phase>=50) value|=1U<<3;
            if ((0xa5U>>(7-bit))&1) value|=1U<<1;
            if ((0x3cU>>(7-bit))&1) value|=1U<<5;
        }
        uint8_t i2c=3;
        if (t>=12000 && (t-12000)/50<count) i2c=levels[(t-12000)/50];
        if (i2c&1) value|=1U<<6;
        if (i2c&2) value|=1U<<7;
        p->bytes[t]=value;
    }
    return 0;
}
void pattern_fill(const SamplePattern *p, uint64_t first, uint8_t *out, size_t count) {
    size_t offset=(size_t)(first%p->length);
    while (count) {
        size_t n=p->length-offset; if (n>count) n=count;
        memcpy(out,p->bytes+offset,n); out+=n; count-=n; offset=0;
    }
}
