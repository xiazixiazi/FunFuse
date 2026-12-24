/* libpcap workload: compile a BPF filter repeatedly (exercises the
 * pcap_compile / optimizer path in the obfuscated library). */
#include <pcap.h>
#include <stdio.h>

int main(void) {
    struct bpf_program fp;
    pcap_t *p;
    int i, n = 0;
    p = pcap_open_dead(DLT_EN10MB, 65535);
    if (!p) {
        fprintf(stderr, "pcap_open_dead failed\n");
        return 1;
    }
    for (i = 0; i < 20000; i++) {
        if (pcap_compile(p, &fp, "tcp port 80 and host 10.0.0.1", 1,
                         PCAP_NETMASK_UNKNOWN) == 0) {
            n++;
            pcap_freecode(&fp);
        }
    }
    pcap_close(p);
    printf("compiled %d filters\n", n);
    return 0;
}
