#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "tap_interface.h"
#include "tap_install.h"

static BOOL g_running = TRUE;

BOOL WINAPI console_handler(DWORD event) {
    if (event == CTRL_C_EVENT) {
        printf("\n[*] Ctrl+C — завершение...\n");
        g_running = FALSE;
        return TRUE;
    }
    return FALSE;
}

BOOL get_adapter_name(const char* guid, char* name, DWORD name_size) {
    char key_path[512];
    snprintf(key_path, sizeof(key_path),
        "SYSTEM\\CurrentControlSet\\Control\\Network\\"
        "{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection",
        guid);

    WCHAR key_path_w[512];
    MultiByteToWideChar(CP_UTF8, 0, key_path, -1, key_path_w, 512);

    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path_w,
        0, KEY_READ, &key) != ERROR_SUCCESS) {
        return FALSE;
    }

    WCHAR name_w[256] = { 0 };
    DWORD size = sizeof(name_w);
    BOOL result = (RegQueryValueExW(key, L"Name", NULL, NULL,
        (BYTE*)name_w, &size) == ERROR_SUCCESS);
    RegCloseKey(key);

    if (result) {
        WideCharToMultiByte(CP_UTF8, 0, name_w, -1,
            name, name_size, NULL, NULL);
    }

    return result;
}

BOOL check_admin(void) {
    BOOL is_admin = FALSE;
    HANDLE token;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elev;
        DWORD size;
        if (GetTokenInformation(token, TokenElevation,
            &elev, sizeof(elev), &size)) {
            is_admin = elev.TokenIsElevated;
        }
        CloseHandle(token);
    }
    return is_admin;
}

BOOL ask_yes_no(const char* question) {
    char input[8];
    printf("%s (y/n): ", question);
    fflush(stdout);
    if (fgets(input, sizeof(input), stdin) == NULL) return FALSE;
    return (input[0] == 'y' || input[0] == 'Y');
}

// Вся логика работы моста — открытие, настройка, запуск, ожидание
BOOL run_bridge(const char* guid1, const char* guid2,
    const char* name1, const char* name2,
    int bridge_idx) {
    TapInterface iface1, iface2;
    memset(&iface1, 0, sizeof(TapInterface));
    memset(&iface2, 0, sizeof(TapInterface));
    iface1.handle = INVALID_HANDLE_VALUE;
    iface2.handle = INVALID_HANDLE_VALUE;

    // Открываем адаптеры
    if (!tap_open(&iface1, guid1)) {
        return FALSE;
    }
    if (!tap_open(&iface2, guid2)) {
        tap_close(&iface1);
        return FALSE;
    }

    // Получаем имена
    get_adapter_name(guid1, iface1.name, sizeof(iface1.name));
    get_adapter_name(guid2, iface2.name, sizeof(iface2.name));

    printf("\n[*] Адаптер 1: \"%s\"\n", iface1.name);
    printf("[*] Адаптер 2: \"%s\"\n\n", iface2.name);

    // Поднимаем интерфейсы
    tap_set_status(&iface1, TRUE);
    tap_set_status(&iface2, TRUE);

    // Назначаем IP на основе индекса
    char ip1[32], ip2[32];
    snprintf(ip1, sizeof(ip1), "10.0.0.%d", bridge_idx);
    snprintf(ip2, sizeof(ip2), "10.0.0.%d", bridge_idx + 1);

    printf("\n[*] Назначаем IP адреса...\n");

    char cmd[512];
    snprintf(cmd, sizeof(cmd),
        "netsh interface ip set address name=\"%s\" static %s 255.255.255.0 %s",
        iface1.name, ip1, ip1);
    system(cmd);

    snprintf(cmd, sizeof(cmd),
        "netsh interface ip set address name=\"%s\" static %s 255.255.255.0 %s",
        iface2.name, ip2, ip2);
    system(cmd);

    printf("[+] Адаптер 1: %s\n", ip1);
    printf("[+] Адаптер 2: %s\n\n", ip2);

    // Запускаем мост
    BridgeContext ctx1 = { &iface1, &iface2, TRUE, "1->2" };
    BridgeContext ctx2 = { &iface2, &iface1, TRUE, "2->1" };

    SetConsoleCtrlHandler(console_handler, TRUE);

    HANDLE threads[2];
    threads[0] = CreateThread(NULL, 0, bridge_thread, &ctx1, 0, NULL);
    threads[1] = CreateThread(NULL, 0, bridge_thread, &ctx2, 0, NULL);

    if (!threads[0] || !threads[1]) {
        fprintf(stderr, "[-] Не удалось создать потоки: %lu\n", GetLastError());
        tap_close(&iface1);
        tap_close(&iface2);
        return FALSE;
    }

    printf("[+] Мост запущен!\n");
    printf("[*] Тест: ping %s -S %s\n", ip2, ip1);
    printf("[*] Нажмите Ctrl+C для остановки...\n\n");

    // Ждём Ctrl+C
    while (g_running) Sleep(500);

    // Останавливаем потоки
    ctx1.running = FALSE;
    ctx2.running = FALSE;
    CancelIoEx(iface1.handle, &iface1.read_ol);
    CancelIoEx(iface2.handle, &iface2.read_ol);
    WaitForMultipleObjects(2, threads, TRUE, 3000);

    CloseHandle(threads[0]);
    CloseHandle(threads[1]);
    tap_close(&iface1);
    tap_close(&iface2);

    return TRUE;
}

int main(void) {
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);

    printf("╔══════════════════════════════╗\n");
    printf("║          TAP Bridge          ║\n");
    printf("╚══════════════════════════════╝\n\n");

    if (!check_admin()) {
        fprintf(stderr, "[-] Запустите программу от имени администратора!\n");
        system("pause");
        return 1;
    }
    printf("[+] Права администратора: OK\n\n");

    // Подбираем свободный индекс
    int bridge_idx = find_free_bridge_index();
    if (bridge_idx == -1) {
        fprintf(stderr, "[-] Не удалось найти свободные имена для адаптеров\n");
        system("pause");
        return 1;
    }

    char name1[64], name2[64];
    snprintf(name1, sizeof(name1), "TapBridge-%d", bridge_idx);
    snprintf(name2, sizeof(name2), "TapBridge-%d", bridge_idx + 1);
    printf("[*] Используем имена: %s и %s\n\n", name1, name2);

    // Создаём адаптеры
    char guid1[64] = { 0 };
    char guid2[64] = { 0 };

    printf("[*] Создаём TAP адаптер 1...\n");
    if (!tap_create_adapter(guid1, sizeof(guid1))) {
        fprintf(stderr, "[-] Не удалось создать адаптер 1\n");
        system("pause");
        return 1;
    }

    printf("\n[*] Создаём TAP адаптер 2...\n");
    if (!tap_create_adapter(guid2, sizeof(guid2))) {
        fprintf(stderr, "[-] Не удалось создать адаптер 2\n");
        tap_remove_adapter(guid1);
        system("pause");
        return 1;
    }

    printf("\n[+] Оба адаптера созданы!\n");
    printf("[*] GUID 1: %s\n", guid1);
    printf("[*] GUID 2: %s\n\n", guid2);

    // Переименовываем
    tap_rename_adapter(guid1, name1);
    tap_rename_adapter(guid2, name2);

    // Запускаем мост
    run_bridge(guid1, guid2, name1, name2, bridge_idx);

    // Спрашиваем об удалении
    printf("\n");
    if (ask_yes_no("[?] Удалить созданные TAP адаптеры?")) {
        printf("[*] Удаляем адаптеры...\n");
        tap_remove_adapter(guid1);
        tap_remove_adapter(guid2);
        printf("[+] Адаптеры удалены\n");
    }
    else {
        printf("[*] Адаптеры оставлены в системе\n");
        printf("[*] GUID 1: %s\n", guid1);
        printf("[*] GUID 2: %s\n", guid2);
    }

    printf("\n[+] Завершено.\n");
    system("pause");
    return 0;
}