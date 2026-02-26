#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "tap_interface.h"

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
    HKEY key;

    snprintf(key_path, sizeof(key_path),
        "SYSTEM\\CurrentControlSet\\Control\\Network\\"
        "{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection",
        guid);

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key_path,
        0, KEY_READ, &key) != ERROR_SUCCESS) {
        return FALSE;
    }

    DWORD type, size = name_size;
    BOOL result = (RegQueryValueExA(key, "Name", NULL, &type,
        (BYTE*)name, &size) == ERROR_SUCCESS);
    RegCloseKey(key);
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

int main(void) {
    SetConsoleOutputCP(65001);  // UTF-8
    printf("╔══════════════════════════════╗\n");
    printf("║      TAP Bridge v1.0         ║\n");
    printf("╚══════════════════════════════╝\n\n");

    /* --- Проверка прав --- */
    if (!check_admin()) {
        fprintf(stderr, "[-] Запустите программу от имени администратора!\n");
        system("pause");
        return 1;
    }
    printf("[+] Права администратора: OK\n\n");

    /* --- Поиск адаптеров --- */
    char guids[MAX_ADAPTERS][64];
    int  adapter_count = 0;

    printf("[*] Ищем TAP адаптеры...\n");
    if (!tap_find_adapters(guids, &adapter_count)) {
        fprintf(stderr, "[-] TAP адаптеры не найдены!\n");
        fprintf(stderr, "    Установите tap-windows драйвер.\n");
        system("pause");
        return 1;
    }

    if (adapter_count < 2) {
        fprintf(stderr, "[-] Найдено %d адаптер(ов), нужно минимум 2.\n",
            adapter_count);
        fprintf(stderr, "    Создайте второй адаптер (шаг 3 инструкции).\n");
        system("pause");
        return 1;
    }

    printf("\n[+] Найдено адаптеров: %d\n\n", adapter_count);

    /* --- Открываем два адаптера --- */
    TapInterface iface1, iface2;
    memset(&iface1, 0, sizeof(TapInterface));
    memset(&iface2, 0, sizeof(TapInterface));
    iface1.handle = INVALID_HANDLE_VALUE;
    iface2.handle = INVALID_HANDLE_VALUE;

    if (!tap_open(&iface1, guids[0])) {
        system("pause");
        return 1;
    }
    if (!tap_open(&iface2, guids[1])) {
        tap_close(&iface1);
        system("pause");
        return 1;
    }

    /* --- Получаем имена адаптеров --- */
    if (!get_adapter_name(guids[0], iface1.name, sizeof(iface1.name))) {
        strncpy_s(iface1.name, sizeof(iface1.name), guids[0], sizeof(iface1.name) - 1);
    }
    if (!get_adapter_name(guids[1], iface2.name, sizeof(iface2.name))) {
        strncpy_s(iface2.name, sizeof(iface2.name), guids[1], sizeof(iface2.name) - 1);
    }

    printf("\n[*] Адаптер 1: \"%s\"\n", iface1.name);
    printf("[*] Адаптер 2: \"%s\"\n\n", iface2.name);

    /* --- Поднимаем интерфейсы --- */
    tap_set_status(&iface1, TRUE);
    tap_set_status(&iface2, TRUE);

    /* --- Назначаем IP --- */
    printf("\n[*] Назначаем IP адреса...\n");

    char cmd[512];
    snprintf(cmd, sizeof(cmd),
        "netsh interface ip set address name=\"%s\" static 10.0.0.1 255.255.255.0 10.0.0.1",
        iface1.name);
    system(cmd);

    snprintf(cmd, sizeof(cmd),
        "netsh interface ip set address name=\"%s\" static 10.0.0.2 255.255.255.0 10.0.0.2",
        iface2.name);
    system(cmd);

    printf("\n[+] Адаптер 1: 10.0.0.1\n");
    printf("[+] Адаптер 2: 10.0.0.2\n\n");

    /* --- Запускаем мост --- */
    BridgeContext ctx1 = { &iface1, &iface2, TRUE, "1->2" };
    BridgeContext ctx2 = { &iface2, &iface1, TRUE, "2->1" };

    SetConsoleCtrlHandler(console_handler, TRUE);

    HANDLE threads[2];
    threads[0] = CreateThread(NULL, 0, bridge_thread, &ctx1, 0, NULL);
    threads[1] = CreateThread(NULL, 0, bridge_thread, &ctx2, 0, NULL);

    if (!threads[0] || !threads[1]) {
        fprintf(stderr, "[-] Не удалось создать потоки: %lu\n", GetLastError());
        goto cleanup;
    }

    printf("[+] Мост запущен!\n");
    printf("[*] Для теста откройте другую командную строку и выполните:\n");
    printf("    ping 10.0.0.2 -S 10.0.0.1\n\n");
    printf("[*] Нажмите Ctrl+C для остановки...\n\n");

    while (g_running) Sleep(500);

    /* --- Остановка --- */
    printf("\n[*] Останавливаем потоки...\n");
    ctx1.running = FALSE;
    ctx2.running = FALSE;
    CancelIoEx(iface1.handle, &iface1.read_ol);
    CancelIoEx(iface2.handle, &iface2.read_ol);
    WaitForMultipleObjects(2, threads, TRUE, 3000);

cleanup:
    if (threads[0]) CloseHandle(threads[0]);
    if (threads[1]) CloseHandle(threads[1]);
    tap_close(&iface1);
    tap_close(&iface2);

    printf("\n[+] Завершено.\n");
    system("pause");
    return 0;
}