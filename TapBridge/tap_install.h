#ifndef TAP_INSTALL_H
#define TAP_INSTALL_H

#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <newdev.h>
#include <stdio.h>
#include <stdlib.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "newdev.lib")

// Аппаратный ID TAP драйвера — строка из INF файла tap-windows
#define TAP_HARDWARE_ID     "tap0901"
// Путь к INF файлу установленного драйвера
#define TAP_INF_PATH        "C:\\Program Files\\TAP-Windows\\driver\\OemVista.inf"

// Создать новый TAP адаптер, записать его GUID в out_guid
BOOL tap_create_adapter(char* out_guid, DWORD out_guid_size);

// Удалить TAP адаптер по его GUID
BOOL tap_remove_adapter(const char* guid);

// Переименовать адаптер (для удобства)
BOOL tap_rename_adapter(const char* guid, const char* new_name);

// Найти свободный индекс для пары TapBridge-N / TapBridge-(N+1)
int find_free_bridge_index(void);
#endif