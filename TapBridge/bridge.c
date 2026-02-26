#include "tap_interface.h"

DWORD WINAPI bridge_thread(LPVOID param) {
    BridgeContext* ctx = (BridgeContext*)param;
    BYTE      packet[PACKET_BUFFER_SIZE];
    DWORD     len;
    ULONGLONG packets = 0;

    printf("[*] Поток моста '%s' запущен\n", ctx->name);

    while (ctx->running) {
        if (!tap_read_packet(ctx->src, packet, &len)) {
            DWORD err = GetLastError();
            if (err == ERROR_OPERATION_ABORTED ||
                err == ERROR_INVALID_HANDLE) {
                break;
            }
            Sleep(10);
            continue;
        }

        if (len == 0) continue;

        if (!tap_write_packet(ctx->dst, packet, len)) {
            fprintf(stderr, "[-] Ошибка записи [%s]: %lu\n",
                ctx->name, GetLastError());
        }

        packets++;
        if (packets % 100 == 0) {
            printf("[*] %s: %llu пакетов\n", ctx->name, packets);
        }
    }

    printf("[*] Поток моста '%s' завершён. Пакетов: %llu\n",
        ctx->name, packets);
    return 0;
}