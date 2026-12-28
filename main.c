#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/net/net.h>
#include <psp2/sysmodule.h>
#include <psp2/power.h>

#define PORT 8080

static volatile int running = 1;
static SceUID thid = -1;
static char netmem[64 * 1024];

static void init_net(void) {
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    if (sceNetShowNetstat() == SCE_NET_ERROR_ENOTINIT) {
        SceNetInitParam p;
        p.memory = netmem;
        p.size = sizeof(netmem);
        p.flags = 0;
        sceNetInit(&p);
    }
}

static int open_server(void) {
    int s = sceNetSocket("vitabatt", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
    if (s < 0) return -1;

    int on = 1;
    sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &on, sizeof(on));
    sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &on, sizeof(on));

    SceNetSockaddrIn a;
    sceClibMemset(&a, 0, sizeof(a));
    a.sin_family = SCE_NET_AF_INET;
    a.sin_port = sceNetHtons(PORT);
    a.sin_addr.s_addr = sceNetHtonl(SCE_NET_INADDR_ANY);

    if (sceNetBind(s, (SceNetSockaddr *)&a, sizeof(a)) < 0 ||
        sceNetListen(s, 4) < 0) {
        sceNetSocketClose(s);
        return -1;
    }
    return s;
}

static void answer(int c) {
    int off = 0;
    int timeout = 2 * 1000 * 1000;
    sceNetSetsockopt(c, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &off, sizeof(off));
    sceNetSetsockopt(c, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &timeout, sizeof(timeout));

    char req[512];
    sceNetRecv(c, req, sizeof(req), 0);

    char body[16];
    int len = sceClibSnprintf(body, sizeof(body), "%d", scePowerGetBatteryLifePercent());

    char res[160];
    int n = sceClibSnprintf(res, sizeof(res),
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
        "Content-Length: %d\r\nConnection: close\r\n\r\n%s", len, body);
    sceNetSend(c, res, n, 0);
}

static int server_thread(SceSize args, void *argp) {
    sceKernelDelayThread(10 * 1000 * 1000);
    init_net();

    int s = -1, idle = 0;
    while (running) {
        if (s < 0) {
            s = open_server();
            idle = 0;
            if (s < 0) {
                sceKernelDelayThread(5 * 1000 * 1000);
                continue;
            }
        }
        int c = sceNetAccept(s, NULL, NULL);
        if (c >= 0) {
            answer(c);
            sceNetSocketClose(c);
            idle = 0;
        } else {
            sceKernelDelayThread(500 * 1000);
            /* reopen once a minute: survives sleep and Wi-Fi reconnects */
            if (++idle >= 120) {
                sceNetSocketClose(s);
                s = -1;
            }
        }
    }
    if (s >= 0) sceNetSocketClose(s);
    return sceKernelExitDeleteThread(0);
}

void _start() __attribute__((weak, alias("module_start")));
int module_start(SceSize argc, const void *args) {
    thid = sceKernelCreateThread("vitabatt", server_thread, 0x10000100, 0x4000, 0, 0, NULL);
    if (thid >= 0) sceKernelStartThread(thid, 0, NULL);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    running = 0;
    if (thid >= 0) sceKernelWaitThreadEnd(thid, NULL, NULL);
    return SCE_KERNEL_STOP_SUCCESS;
}
