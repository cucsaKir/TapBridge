#ifndef TAP_INTERFACE_H
#define TAP_INTERFACE_H

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>


#define TAP_WIN_COMPONENT_ID    "tap0901"
#define NETWORK_CONNECTIONS_KEY \
    "SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}"

#define TAP_WIN_IOCTL_GET_MAC           CTL_CODE(FILE_DEVICE_UNKNOWN, 1, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TAP_WIN_IOCTL_GET_VERSION       CTL_CODE(FILE_DEVICE_UNKNOWN, 2, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TAP_WIN_IOCTL_GET_MTU           CTL_CODE(FILE_DEVICE_UNKNOWN, 3, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TAP_WIN_IOCTL_SET_MEDIA_STATUS  CTL_CODE(FILE_DEVICE_UNKNOWN, 6, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define TAP_WIN_IOCTL_CONFIG_TUN        CTL_CODE(FILE_DEVICE_UNKNOWN, 10, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define MAX_ADAPTERS        16
#define PACKET_BUFFER_SIZE  65536

typedef struct {
    HANDLE      handle;
    char        name[256];
    char        guid[64];
    BYTE        mac[6];
    DWORD       mtu;
    OVERLAPPED  read_ol;
    OVERLAPPED  write_ol;
    BYTE        read_buf[PACKET_BUFFER_SIZE];
    BYTE        write_buf[PACKET_BUFFER_SIZE];
} TapInterface;

BOOL tap_find_adapters(char guids[][64], int *count);
BOOL tap_open(TapInterface *iface, const char *guid);
BOOL tap_set_status(TapInterface *iface, BOOL connected);
BOOL tap_set_ip(TapInterface *iface, const char *ip, const char *mask, const char *gw);
BOOL tap_read_packet(TapInterface *iface, BYTE *buf, DWORD *len);
BOOL tap_write_packet(TapInterface *iface, const BYTE *buf, DWORD len);
void tap_close(TapInterface *iface);

typedef struct {
    TapInterface* src;
    TapInterface* dst;
    BOOL          running;
    const char* name;
} BridgeContext;

DWORD WINAPI bridge_thread(LPVOID param);

#endif