#include <stdio.h>
#include <windows.h>
#include <tcpmib.h>
typedef struct WT_TcpConnSnap {
    unsigned long pid;
    int is_v6;
    union {
        struct { DWORD local; DWORD remote; } v4;
        struct { UCHAR local[16]; UCHAR remote[16]; } v6;
    } a;
    unsigned short local_port;
    unsigned short remote_port;
    unsigned long long bytes_in;
    unsigned long long bytes_out;
    int ok;
} WT_TcpConnSnap;
int main(void) {
  printf("WT_TcpConnSnap=%zu *1024=%zu\n", sizeof(WT_TcpConnSnap), sizeof(WT_TcpConnSnap)*1024);
  printf("process_page_heap=%zu\n", (size_t)8192*1712);
  return 0;
}
