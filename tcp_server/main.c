#include "server.h"
#include "protocol.h"
#include "include/logiccap_uapi.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void usage(const char *program) {
    printf("Usage: %s (--mock | --device) [options]\n"
        "  --bind IPv4              default 0.0.0.0\n"
        "  --port 0..65535           default 5000; 0 selects a test port\n"
        "  --device-path PATH        default /dev/logiccap0\n"
        "  --pattern counter8|protocols (mock, default counter8)\n"
        "  --mock-chunk BYTES        partial read size, default 65536\n"
        "  --mock-error-after N      inject capture error after N frames\n"
        "  --mock-error overrun|io   default overrun\n"
        "  --mock-start-error io|busy|invalid|nodev\n"
        "  --mock-stop-error timeout-once|timeout-always|io\n"
        "  --mock-control-delay-ms N --mock-stop-delay-ms N\n"
        "  --mock-interval-us N      test frame cadence; default real 10MHz\n"
        "  --mock-sequence-start N   wraparound test hook, default 0\n"
        "  --send-buffer BYTES       socket backpressure test hook\n",program);
}
static unsigned long long number(const char *text, unsigned long long maximum) {
    char *end; errno=0; unsigned long long value=strtoull(text,&end,0);
    if (errno || !*text || *text=='-' || *end || value>maximum) {
        fprintf(stderr,"Invalid number: %s\n",text); exit(2);
    }
    return value;
}
int main(int argc, char **argv) {
    ServerOptions o={.bind_address="0.0.0.0",.device_path=LA_DEVICE_PATH,.pattern="counter8",
        .port=5000,.mock_chunk=65536,.mock_error_after=-1,.mock_error=EOVERFLOW};
    int mode=0; bool mock_options=false;
    for (int i=1;i<argc;++i) {
        const char *key=argv[i];
        if (!strcmp(key,"--help") || !strcmp(key,"-h")) { usage(argv[0]); return 0; }
        if (!strcmp(key,"--mock") || !strcmp(key,"--device")) {
            if (mode) { fprintf(stderr,"Choose exactly one backend\n"); return 2; }
            mode=!strcmp(key,"--mock")?1:2; o.mock=mode==1; continue;
        }
        if (i+1>=argc) { usage(argv[0]); return 2; }
        const char *value=argv[++i];
        if (!strcmp(key,"--bind")) o.bind_address=value;
        else if (!strcmp(key,"--port")) o.port=(uint16_t)number(value,65535);
        else if (!strcmp(key,"--device-path")) o.device_path=value;
        else if (!strcmp(key,"--send-buffer")) o.send_buffer=(int)number(value,INT_MAX);
        else {
            mock_options=true;
            if (!strcmp(key,"--pattern")) o.pattern=value;
            else if (!strcmp(key,"--mock-chunk")) o.mock_chunk=(size_t)number(value,FRAME_BYTES);
            else if (!strcmp(key,"--mock-error-after")) o.mock_error_after=(int)number(value,INT_MAX);
            else if (!strcmp(key,"--mock-error")) {
                if (!strcmp(value,"overrun")) o.mock_error=EOVERFLOW;
                else if (!strcmp(value,"io")) o.mock_error=EIO;
                else goto invalid;
            } else if (!strcmp(key,"--mock-start-error")) {
                if (!strcmp(value,"io")) o.mock_start_error=EIO;
                else if (!strcmp(value,"busy")) o.mock_start_error=EBUSY;
                else if (!strcmp(value,"invalid")) o.mock_start_error=EINVAL;
                else if (!strcmp(value,"nodev")) o.mock_start_error=ENODEV;
                else goto invalid;
            } else if (!strcmp(key,"--mock-stop-error")) {
                if (!strcmp(value,"timeout-once")) o.mock_stop_mode=1;
                else if (!strcmp(value,"timeout-always")) o.mock_stop_mode=2;
                else if (!strcmp(value,"io")) o.mock_stop_mode=3;
                else goto invalid;
            } else if (!strcmp(key,"--mock-control-delay-ms")) o.mock_control_delay_ms=(unsigned)number(value,60000);
            else if (!strcmp(key,"--mock-stop-delay-ms")) o.mock_stop_delay_ms=(unsigned)number(value,60000);
            else if (!strcmp(key,"--mock-interval-us")) o.mock_interval_us=(unsigned)number(value,10000000);
            else if (!strcmp(key,"--mock-sequence-start")) o.mock_sequence_start=(uint32_t)number(value,UINT32_MAX);
            else goto invalid;
        }
        continue;
invalid:
        fprintf(stderr,"Invalid option: %s %s\n",key,value); return 2;
    }
    if (!mode || !o.mock_chunk || (!o.mock && mock_options) ||
        (strcmp(o.pattern,"counter8") && strcmp(o.pattern,"protocols"))) {
        usage(argv[0]); return 2;
    }
    int rc=server_run(&o);
    if (rc) { fprintf(stderr,"tcp_server: %s\n",strerror(-rc)); return 1; }
    return 0;
}
