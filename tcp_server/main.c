#include "server.h"
#include "include/logiccap_uapi.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void usage(const char *program) {
    printf("Usage: %s --device [options]\n"
        "  --bind IPv4              default 0.0.0.0\n"
        "  --port 1..65535           default 5000\n"
        "  --device-path PATH        default /dev/logiccap0\n",program);
}
static uint16_t port_number(const char *text) {
    char *end; errno=0; unsigned long value=strtoul(text,&end,0);
    if (errno || !*text || *text=='-' || *end || !value || value>65535) {
        fprintf(stderr,"Invalid port: %s\n",text); exit(2);
    }
    return (uint16_t)value;
}
int main(int argc, char **argv) {
    ServerOptions o={.bind_address="0.0.0.0",.device_path=LA_DEVICE_PATH,.port=5000};
    int device_mode=0;
    for (int i=1;i<argc;++i) {
        const char *key=argv[i];
        if (!strcmp(key,"--help") || !strcmp(key,"-h")) { usage(argv[0]); return 0; }
        if (!strcmp(key,"--device")) {
            if (device_mode) { fprintf(stderr,"Duplicate --device option\n"); return 2; }
            device_mode=1; continue;
        }
        if (strcmp(key,"--bind") && strcmp(key,"--port") && strcmp(key,"--device-path")) {
            fprintf(stderr,"Invalid option: %s\n",key); return 2;
        }
        if (i+1>=argc) { usage(argv[0]); return 2; }
        const char *value=argv[++i];
        if (!strcmp(key,"--bind")) o.bind_address=value;
        else if (!strcmp(key,"--port")) o.port=port_number(value);
        else o.device_path=value;
    }
    if (!device_mode) { usage(argv[0]); return 2; }
    int rc=server_run(&o);
    if (rc) { fprintf(stderr,"tcp_server: %s\n",strerror(-rc)); return 1; }
    return 0;
}
