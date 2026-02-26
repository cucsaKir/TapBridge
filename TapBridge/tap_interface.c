#include "tap_interface.h"
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdlib.h>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

BOOL tap_find_adapters(char guids[][64], int* count) {
    HKEY net_key;
    char enum_name[256];
    DWORD i = 0, len;
    *count = 0;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, NETWORK_CONNECTIONS_KEY,
        0, KEY_READ, &net_key) != ERROR_SUCCESS) {
        fprintf(stderr, "[-] Не удалось открыть ключ реестра\n");
        return FALSE;
    }

    while (len = sizeof(enum_name),
        RegEnumKeyExA(net_key, i, enum_name,
            &len, NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {

        char device_path[256];
        snprintf(device_path, sizeof(device_path),
            "\\\\.\\Global\\%s.tap", enum_name);

        HANDLE test = CreateFileA(
            device_path,
            GENERIC_READ | GENERIC_WRITE,
            0, NULL,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_SYSTEM | FILE_FLAG_OVERLAPPED,
            NULL
        );

        if (test != INVALID_HANDLE_VALUE) {
            strncpy_s(guids[*count], 64, enum_name, 63);
            guids[*count][63] = '\0';
            (*count)++;
            CloseHandle(test);
            printf("[+] Найден TAP адаптер: %s\n", enum_name);
        }

        i++;
        if (*count >= MAX_ADAPTERS) break;
    }

    RegCloseKey(net_key);
    return (*count > 0);
}

BOOL tap_open(TapInterface* iface, const char* guid) {
    char device_path[256];
    snprintf(device_path, sizeof(device_path),
        "\\\\.\\Global\\%s.tap", guid);

    iface->handle = CreateFileA(
        device_path,
        GENERIC_READ | GENERIC_WRITE,
        0, NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_SYSTEM | FILE_FLAG_OVERLAPPED,
        NULL
    );

    if (iface->handle == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "[-] Не удалось открыть устройство: %s (ошибка %lu)\n",
            device_path, GetLastError());
        return FALSE;
    }

    strncpy_s(iface->guid, sizeof(iface->guid), guid, sizeof(iface->guid) - 1);
    iface->guid[sizeof(iface->guid) - 1] = '\0';

    DWORD len;

    DeviceIoControl(iface->handle, TAP_WIN_IOCTL_GET_MAC,
        iface->mac, sizeof(iface->mac),
        iface->mac, sizeof(iface->mac),
        &len, NULL);

    DeviceIoControl(iface->handle, TAP_WIN_IOCTL_GET_MTU,
        &iface->mtu, sizeof(iface->mtu),
        &iface->mtu, sizeof(iface->mtu),
        &len, NULL);

    memset(&iface->read_ol, 0, sizeof(OVERLAPPED));
    memset(&iface->write_ol, 0, sizeof(OVERLAPPED));
    iface->read_ol.hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    iface->write_ol.hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);

    printf("[+] Открыт: %s | MTU=%lu | MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
        guid, iface->mtu,
        iface->mac[0], iface->mac[1], iface->mac[2],
        iface->mac[3], iface->mac[4], iface->mac[5]);

    return TRUE;
}

BOOL tap_set_status(TapInterface* iface, BOOL connected) {
    DWORD status = connected ? 1 : 0;
    DWORD len;
    BOOL result = DeviceIoControl(
        iface->handle,
        TAP_WIN_IOCTL_SET_MEDIA_STATUS,
        &status, sizeof(status),
        &status, sizeof(status),
        &len, NULL
    );
    printf("[%s] Статус адаптера %s: %s\n",
        result ? "+" : "-",
        iface->guid,
        connected ? "UP" : "DOWN");
    return result;
}

BOOL tap_set_ip(TapInterface* iface, const char* ip,
    const char* mask, const char* gw) {
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
        "netsh interface ip set address name=\"%s\" static %s %s %s",
        iface->name, ip, mask, gw);
    printf("[*] %s\n", cmd);
    return (system(cmd) == 0);
}

BOOL tap_read_packet(TapInterface* iface, BYTE* buf, DWORD* len) {
    DWORD bytes_read = 0;

    if (!ReadFile(iface->handle, buf, PACKET_BUFFER_SIZE,
        &bytes_read, &iface->read_ol)) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return FALSE;
        }
        if (!GetOverlappedResult(iface->handle, &iface->read_ol,
            &bytes_read, TRUE)) {
            return FALSE;
        }
    }

    *len = bytes_read;
    ResetEvent(iface->read_ol.hEvent);
    return TRUE;
}

BOOL tap_write_packet(TapInterface* iface, const BYTE* buf, DWORD len) {
    DWORD bytes_written = 0;

    if (!WriteFile(iface->handle, buf, len,
        &bytes_written, &iface->write_ol)) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return FALSE;
        }
        if (!GetOverlappedResult(iface->handle, &iface->write_ol,
            &bytes_written, TRUE)) {
            return FALSE;
        }
    }

    ResetEvent(iface->write_ol.hEvent);
    return (bytes_written == len);
}

void tap_close(TapInterface* iface) {
    if (iface->handle != INVALID_HANDLE_VALUE) {
        tap_set_status(iface, FALSE);
        CloseHandle(iface->read_ol.hEvent);
        CloseHandle(iface->write_ol.hEvent);
        CloseHandle(iface->handle);
        iface->handle = INVALID_HANDLE_VALUE;
        printf("[+] Адаптер %s закрыт\n", iface->guid);
    }
}