#include "tap_install.h"
#include "tap_interface.h"
#include <iphlpapi.h>

#pragma comment(lib, "iphlpapi.lib")

// Найти путь к INF файлу в реестре — на случай если TAP установлен не в стандартную папку
static BOOL find_inf_path(char* inf_path, DWORD size) {
    // Сначала пробуем стандартный путь
    if (GetFileAttributesA(TAP_INF_PATH) != INVALID_FILE_ATTRIBUTES) {
        strncpy_s(inf_path, size, TAP_INF_PATH, size - 1);
        return TRUE;
    }

    // Если не найден — ищем через реестр
    HKEY key;
    char reg_path[] = "SOFTWARE\\TAP-Windows";

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, reg_path,
        0, KEY_READ, &key) == ERROR_SUCCESS) {
        char install_dir[MAX_PATH];
        DWORD dir_size = sizeof(install_dir);

        if (RegQueryValueExA(key, "Install_Dir", NULL, NULL,
            (BYTE*)install_dir, &dir_size) == ERROR_SUCCESS) {
            // Формируем полный путь к INF
            snprintf(inf_path, size, "%s\\driver\\OemVista.inf", install_dir);
            RegCloseKey(key);

            if (GetFileAttributesA(inf_path) != INVALID_FILE_ATTRIBUTES) {
                return TRUE;
            }
        }
        RegCloseKey(key);
    }

    fprintf(stderr, "[-] INF файл не найден. Убедитесь что tap-windows установлен.\n");
    return FALSE;
}

// Получить GUID адаптера по его InstanceId из реестра устройств
static BOOL get_adapter_guid_by_instance(const char* instance_id,
    char* out_guid, DWORD out_size) {
    // Путь в реестре где хранятся GUID сетевых адаптеров
    char key_path[512];
    snprintf(key_path, sizeof(key_path),
        "SYSTEM\\CurrentControlSet\\Control\\Network\\"
        "{4D36E972-E325-11CE-BFC1-08002BE10318}");

    HKEY net_key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key_path,
        0, KEY_READ, &net_key) != ERROR_SUCCESS) {
        return FALSE;
    }

    // Перебираем все подключи
    char guid_str[64];
    DWORD i = 0, len;
    BOOL found = FALSE;

    while (len = sizeof(guid_str),
        RegEnumKeyExA(net_key, i, guid_str, &len,
            NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {

        // Для каждого GUID читаем PnpInstanceID
        char sub_path[512];
        snprintf(sub_path, sizeof(sub_path), "%s\\%s\\Connection",
            key_path, guid_str);

        HKEY conn_key;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, sub_path,
            0, KEY_READ, &conn_key) == ERROR_SUCCESS) {
            char pnp_id[256];
            DWORD pnp_size = sizeof(pnp_id);

            if (RegQueryValueExA(conn_key, "PnpInstanceID", NULL, NULL,
                (BYTE*)pnp_id, &pnp_size) == ERROR_SUCCESS) {
                // Сравниваем с переданным InstanceId
                if (_stricmp(pnp_id, instance_id) == 0) {
                    strncpy_s(out_guid, out_size, guid_str, out_size - 1);
                    found = TRUE;
                }
            }
            RegCloseKey(conn_key);
        }

        if (found) break;
        i++;
    }

    RegCloseKey(net_key);
    return found;
}

BOOL tap_create_adapter(char* out_guid, DWORD out_guid_size) {
    // GUID класса сетевых адаптеров — стандартный, одинаковый на всех Windows
    GUID net_class_guid;
    // {4D36E972-E325-11CE-BFC1-08002BE10318}
    net_class_guid.Data1 = 0x4D36E972;
    net_class_guid.Data2 = 0xE325;
    net_class_guid.Data3 = 0x11CE;
    net_class_guid.Data4[0] = 0xBF; net_class_guid.Data4[1] = 0xC1;
    net_class_guid.Data4[2] = 0x08; net_class_guid.Data4[3] = 0x00;
    net_class_guid.Data4[4] = 0x2B; net_class_guid.Data4[5] = 0xE1;
    net_class_guid.Data4[6] = 0x03; net_class_guid.Data4[7] = 0x18;

    // Находим INF файл
    char inf_path[MAX_PATH];
    if (!find_inf_path(inf_path, sizeof(inf_path))) {
        return FALSE;
    }
    printf("[*] INF файл: %s\n", inf_path);

    // Создаём набор устройств для класса сетевых адаптеров
    // DIGCF_PRESENT — только присутствующие устройства
    // Передаём NULL чтобы создать пустой набор для установки
    HDEVINFO dev_info = SetupDiCreateDeviceInfoList(&net_class_guid, NULL);
    if (dev_info == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "[-] SetupDiCreateDeviceInfoList: %lu\n", GetLastError());
        return FALSE;
    }

    // Структура с информацией о новом устройстве
    SP_DEVINFO_DATA dev_info_data;
    dev_info_data.cbSize = sizeof(SP_DEVINFO_DATA);

    // Создаём новый элемент устройства в наборе
    if (!SetupDiCreateDeviceInfoA(
        dev_info,
        "NET",              // имя узла в реестре устройств
        &net_class_guid,    // GUID класса
        NULL,               // описание (необязательно)
        NULL,               // родительское окно (нет)
        DICD_GENERATE_ID,   // сгенерировать уникальный InstanceId
        &dev_info_data      // сюда запишется информация об устройстве
    )) {
        fprintf(stderr, "[-] SetupDiCreateDeviceInfo: %lu\n", GetLastError());
        SetupDiDestroyDeviceInfoList(dev_info);
        return FALSE;
    }

    // Устанавливаем HardwareId
    char hardware_id[64] = TAP_HARDWARE_ID;
    // Размер: длина строки + 2 нулевых байта в конце (multi-string terminators)
    DWORD hw_id_size = (DWORD)(strlen(TAP_HARDWARE_ID) + 2);

    if (!SetupDiSetDeviceRegistryPropertyA(
        dev_info,
        &dev_info_data,
        SPDRP_HARDWAREID,       // свойство: Hardware ID
        (BYTE*)hardware_id,
        hw_id_size
    )) {
        fprintf(stderr, "[-] SetupDiSetDeviceRegistryProperty: %lu\n", GetLastError());
        SetupDiDestroyDeviceInfoList(dev_info);
        return FALSE;
    }

    // Регистрируем устройство в системе (добавляем в реестр устройств)
    if (!SetupDiCallClassInstaller(
        DIF_REGISTERDEVICE,  // действие: зарегистрировать устройство
        dev_info,
        &dev_info_data
    )) {
        fprintf(stderr, "[-] SetupDiCallClassInstaller(REGISTER): %lu\n", GetLastError());
        SetupDiDestroyDeviceInfoList(dev_info);
        return FALSE;
    }

    printf("[*] Устройство зарегистрировано, устанавливаем драйвер...\n");

    // Устанавливаем драйвер из INF файла
    // UpdateDriverForPlugAndPlayDevicesA ищет в INF подходящий драйвер по HardwareId
    BOOL reboot_required = FALSE;
    if (!UpdateDriverForPlugAndPlayDevicesA(
        NULL,               // родительское окно (нет)
        TAP_HARDWARE_ID,    // HardwareId для поиска в INF
        inf_path,           // путь к INF файлу
        INSTALLFLAG_FORCE,  // принудительно установить даже если уже есть
        &reboot_required    // нужна ли перезагрузка
    )) {
        DWORD err = GetLastError();
        fprintf(stderr, "[-] UpdateDriverForPlugAndPlayDevices: %lu\n", err);

        // Откатываем регистрацию устройства
        SetupDiCallClassInstaller(DIF_REMOVE, dev_info, &dev_info_data);
        SetupDiDestroyDeviceInfoList(dev_info);
        return FALSE;
    }

    if (reboot_required) {
        printf("[!] Система запросила перезагрузку (обычно не требуется для TAP)\n");
    }

    // Получаем InstanceId созданного устройства
    // InstanceId — уникальный идентификатор вида "ROOT\\NET\\0003"
    char instance_id[256];
    if (!SetupDiGetDeviceInstanceIdA(
        dev_info,
        &dev_info_data,
        instance_id,
        sizeof(instance_id),
        NULL
    )) {
        fprintf(stderr, "[-] SetupDiGetDeviceInstanceId: %lu\n", GetLastError());
        SetupDiDestroyDeviceInfoList(dev_info);
        return FALSE;
    }

    printf("[*] InstanceId: %s\n", instance_id);

    // Небольшая пауза
    printf("[*] Ожидаем инициализации адаптера...\n");
    Sleep(2000);

    // Получаем GUID адаптера через реестр сетевых подключений
    if (!get_adapter_guid_by_instance(instance_id, out_guid, out_guid_size)) {
        fprintf(stderr, "[-] Не удалось получить GUID адаптера\n");
        fprintf(stderr, "    InstanceId: %s\n", instance_id);
        SetupDiDestroyDeviceInfoList(dev_info);
        return FALSE;
    }

    SetupDiDestroyDeviceInfoList(dev_info);
    printf("[+] Адаптер создан, GUID: %s\n", out_guid);
    return TRUE;
}

BOOL tap_remove_adapter(const char* guid) {
    GUID net_class_guid;
    net_class_guid.Data1 = 0x4D36E972;
    net_class_guid.Data2 = 0xE325;
    net_class_guid.Data3 = 0x11CE;
    net_class_guid.Data4[0] = 0xBF; net_class_guid.Data4[1] = 0xC1;
    net_class_guid.Data4[2] = 0x08; net_class_guid.Data4[3] = 0x00;
    net_class_guid.Data4[4] = 0x2B; net_class_guid.Data4[5] = 0xE1;
    net_class_guid.Data4[6] = 0x03; net_class_guid.Data4[7] = 0x18;

    // Получаем список всех установленных сетевых устройств
    HDEVINFO dev_info = SetupDiGetClassDevsA(
        &net_class_guid,
        NULL,
        NULL,
        DIGCF_PRESENT  // только присутствующие в системе
    );

    if (dev_info == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "[-] SetupDiGetClassDevs: %lu\n", GetLastError());
        return FALSE;
    }

    SP_DEVINFO_DATA dev_info_data;
    dev_info_data.cbSize = sizeof(SP_DEVINFO_DATA);

    BOOL found = FALSE;
    DWORD i = 0;

    // Перебираем все сетевые устройства
    while (SetupDiEnumDeviceInfo(dev_info, i, &dev_info_data)) {
        char instance_id[256];

        // Получаем InstanceId текущего устройства
        if (SetupDiGetDeviceInstanceIdA(dev_info, &dev_info_data,
            instance_id, sizeof(instance_id), NULL)) {
            // Ищем соответствующий GUID в реестре
            char found_guid[64];
            if (get_adapter_guid_by_instance(instance_id, found_guid, sizeof(found_guid))) {
                // Сравниваем с искомым GUID
                if (_stricmp(found_guid, guid) == 0) {
                    // Нашли нужное устройство — удаляем
                    if (SetupDiCallClassInstaller(DIF_REMOVE, dev_info, &dev_info_data)) {
                        printf("[+] Адаптер %s удалён\n", guid);
                        found = TRUE;
                    }
                    else {
                        fprintf(stderr, "[-] Ошибка удаления: %lu\n", GetLastError());
                    }
                    break;
                }
            }
        }
        i++;
    }

    if (!found) {
        fprintf(stderr, "[-] Адаптер с GUID %s не найден\n", guid);
    }

    SetupDiDestroyDeviceInfoList(dev_info);
    return found;
}

// Проверить существует ли адаптер с таким именем
static BOOL adapter_name_exists(const char* name) {
    char key_path[] = "SYSTEM\\CurrentControlSet\\Control\\Network\\"
        "{4D36E972-E325-11CE-BFC1-08002BE10318}";
    HKEY net_key;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key_path,
        0, KEY_READ, &net_key) != ERROR_SUCCESS) {
        return FALSE;
    }

    char guid_str[64];
    DWORD i = 0, len;
    BOOL found = FALSE;

    while (len = sizeof(guid_str),
        RegEnumKeyExA(net_key, i, guid_str, &len,
            NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {

        // Читаем имя каждого адаптера
        char sub_path[512];
        snprintf(sub_path, sizeof(sub_path),
            "SYSTEM\\CurrentControlSet\\Control\\Network\\"
            "{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection",
            guid_str);

        WCHAR sub_path_w[512];
        MultiByteToWideChar(CP_UTF8, 0, sub_path, -1, sub_path_w, 512);

        HKEY conn_key;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, sub_path_w,
            0, KEY_READ, &conn_key) == ERROR_SUCCESS) {
            WCHAR adapter_name_w[256] = { 0 };
            DWORD size = sizeof(adapter_name_w);

            if (RegQueryValueExW(conn_key, L"Name", NULL, NULL,
                (BYTE*)adapter_name_w, &size) == ERROR_SUCCESS) {
                // Конвертируем в UTF-8 для сравнения
                char adapter_name[256] = { 0 };
                WideCharToMultiByte(CP_UTF8, 0, adapter_name_w, -1,
                    adapter_name, sizeof(adapter_name), NULL, NULL);

                if (_stricmp(adapter_name, name) == 0) {
                    found = TRUE;
                }
            }
            RegCloseKey(conn_key);
        }

        if (found) break;
        i++;
    }

    RegCloseKey(net_key);
    return found;
}

// Найти свободную пару индексов для имён TapBridge-N и TapBridge-(N+1)
// Возвращает первый свободный индекс (нечётный: 1, 3, 5...)
int find_free_bridge_index(void) {
    for (int idx = 1; idx <= 99; idx += 2) {
        char name1[64], name2[64];
        snprintf(name1, sizeof(name1), "TapBridge-%d", idx);
        snprintf(name2, sizeof(name2), "TapBridge-%d", idx + 1);

        if (!adapter_name_exists(name1) && !adapter_name_exists(name2)) {
            return idx;
        }
    }
    return -1; // не нашли свободную пару (крайне маловероятно)
}

BOOL tap_rename_adapter(const char* guid, const char* new_name) {
    char key_path[512];
    snprintf(key_path, sizeof(key_path),
        "SYSTEM\\CurrentControlSet\\Control\\Network\\"
        "{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection", guid);

    WCHAR key_path_w[512];
    MultiByteToWideChar(CP_UTF8, 0, key_path, -1, key_path_w, 512);

    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path_w,
        0, KEY_READ, &key) != ERROR_SUCCESS) {
        fprintf(stderr, "[-] Не удалось открыть ключ реестра адаптера\n");
        return FALSE;
    }

    // Читаем имя как Wide строку
    WCHAR current_name_w[256] = { 0 };
    DWORD size = sizeof(current_name_w);
    if (RegQueryValueExW(key, L"Name", NULL, NULL,
        (BYTE*)current_name_w, &size) != ERROR_SUCCESS) {
        fprintf(stderr, "[-] Не удалось прочитать имя адаптера\n");
        RegCloseKey(key);
        return FALSE;
    }
    RegCloseKey(key);

    // Конвертируем новое имя в Wide
    WCHAR new_name_w[256] = { 0 };
    MultiByteToWideChar(CP_UTF8, 0, new_name, -1, new_name_w, 256);

    // Формируем команду как Wide строку — минуя кодировку консоли
    WCHAR cmd_w[512];
    _snwprintf_s(cmd_w, 512, _TRUNCATE,
        L"netsh interface set interface name=\"%s\" newname=\"%s\"",
        current_name_w, new_name_w);

    printf("[*] Переименовываем адаптер...\n");

    // Запускаем через CreateProcessW
    STARTUPINFOW si = { 0 };
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;  // скрываем окно консоли дочернего процесса
    PROCESS_INFORMATION pi = { 0 };

    if (!CreateProcessW(NULL, cmd_w, NULL, NULL,
        FALSE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "[-] CreateProcessW: %lu\n", GetLastError());
        return FALSE;
    }

    // Ждём завершения netsh
    WaitForSingleObject(pi.hProcess, 5000);

    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (exit_code != 0) {
        fprintf(stderr, "[-] netsh завершился с кодом %lu\n", exit_code);
        return FALSE;
    }

    printf("[+] Адаптер переименован в \"%s\"\n", new_name);
    return TRUE;
}