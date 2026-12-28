#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/net/net.h>
#include <psp2/sysmodule.h>
#include <psp2/power.h>
#include <psp2/io/fcntl.h>

#define PORT 8080

static volatile int running = 1;
static SceUID thid = -1;
static char netmem[64 * 1024];

static void logmsg(const char *what, int value) {
    char line[96];
    int n = sceClibSnprintf(line, sizeof(line), "%s: 0x%08X\n", what, value);
    SceUID f = sceIoOpen("ux0:data/vitabatt.log",
                         SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (f >= 0) {
        sceIoWrite(f, line, n);
        sceIoClose(f);
    }
}

static void init_net(void) {
    logmsg("sysmodule", sceSysmoduleLoadModule(SCE_SYSMODULE_NET));
    if (sceNetShowNetstat() == SCE_NET_ERROR_ENOTINIT) {
        SceNetInitParam p;
        p.memory = netmem;
        p.size = sizeof(netmem);
        p.flags = 0;
        logmsg("netinit", sceNetInit(&p));
    }
}

static int open_server(void) {
    int s = sceNetSocket("vitabatt", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
    if (s < 0) { logmsg("socket", s); return -1; }

    int on = 1;
    sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &on, sizeof(on));
    sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &on, sizeof(on));

    SceNetSockaddrIn a;
    sceClibMemset(&a, 0, sizeof(a));
    a.sin_family = SCE_NET_AF_INET;
    a.sin_port = sceNetHtons(PORT);
    a.sin_addr.s_addr = sceNetHtonl(SCE_NET_INADDR_ANY);

    int r = sceNetBind(s, (SceNetSockaddr *)&a, sizeof(a));
    if (r >= 0) r = sceNetListen(s, 4);
    if (r < 0) {
        logmsg("bind/listen", r);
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
    logmsg("thread started", 0);
    init_net();

    int s = -1, idle = 0, listening = 0;
    while (running) {
        if (s < 0) {
            s = open_server();
            idle = 0;
            if (s < 0) {
                sceKernelDelayThread(5 * 1000 * 1000);
                continue;
            }
            if (!listening) { logmsg("listening", s); listening = 1; }
        }
        int c = sceNetAccept(s, NULL, NULL);
        if (c >= 0) {
            logmsg("request", c);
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
    logmsg("module_start", 0);
    thid = sceKernelCreateThread("vitabatt", server_thread, 0x10000100, 0x4000, 0, 0, NULL);
    logmsg("thread id", thid);
    if (thid >= 0) logmsg("thread start", sceKernelStartThread(thid, 0, NULL));
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    running = 0;
    if (thid >= 0) sceKernelWaitThreadEnd(thid, NULL, NULL);
    return SCE_KERNEL_STOP_SUCCESS;
}
