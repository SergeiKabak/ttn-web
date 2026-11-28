/*
 * ttn_service_win.c — служба Windows (Service Control Manager).
 *
 * Почему отдельная реализация, а не «sc create + планировщик»: SCM запускает
 * процесс и ждёт, что тот вызовет StartServiceCtrlDispatcher и начнёт
 * сообщать статус. Обычный консольный exe через 30 секунд получит
 * «служба не ответила на запрос запуска» (ошибка 1053).
 *
 * Здесь реализовано всё нужное:
 *   --install-service   CreateService (автозапуск + перезапуск при падении);
 *   --uninstall-service остановка и DeleteService;
 *   --service           StartServiceCtrlDispatcher + рабочий поток.
 *
 * На POSIX файл компилируется в заглушки.
 */

#include "ttn_compat.h"
#include "ttn_service.h"

#if defined(_WIN32)

#include <stdio.h>
#include <string.h>

#include "ttn_http.h" /* ttn_http_stop() при остановке службы */

static SERVICE_STATUS_HANDLE g_status_handle = NULL;
static SERVICE_STATUS g_status;
static HANDLE g_worker = NULL;
static ttn_service_run_fn g_run_server = NULL;
static WCHAR g_service_name[256] = L"ttn-web";

/* ---------------------------------------------------------------------- */
/* Статус службы                                                           */
/* ---------------------------------------------------------------------- */

static void report_status(DWORD state, DWORD exit_code, DWORD wait_hint_ms)
{
    if (!g_status_handle)
        return;

    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwCurrentState = state;
    g_status.dwWin32ExitCode = exit_code;
    g_status.dwWaitHint = wait_hint_ms;
    g_status.dwControlsAccepted = 0;

    switch (state) {
    case SERVICE_RUNNING:
        g_status.dwControlsAccepted =
            SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
        g_status.dwCheckPoint = 0;
        break;
    case SERVICE_START_PENDING:
    case SERVICE_STOP_PENDING:
        g_status.dwCheckPoint++;
        break;
    default:
        g_status.dwCheckPoint = 0;
        break;
    }

    SetServiceStatus(g_status_handle, &g_status);
}

/* ---------------------------------------------------------------------- */
/* Рабочий поток и обработчик команд SCM                                   */
/* ---------------------------------------------------------------------- */

static DWORD WINAPI worker_thread(LPVOID param)
{
    int rc = g_run_server ? g_run_server() : 1;

    (void)param;
    /* Сервер завершился сам (или по STOP) — сообщаем SCM, что служба встала. */
    ttn_logf("Служба: сервер завершился с кодом %d", rc);
    report_status(SERVICE_STOPPED, (DWORD)rc, 0);
    return (DWORD)rc;
}

static DWORD WINAPI service_ctrl(DWORD control, DWORD event_type, LPVOID data,
                                 LPVOID context)
{
    (void)event_type;
    (void)data;
    (void)context;

    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        ttn_logf("Служба: получена команда остановки (код %lu)",
                 (unsigned long)control);
        report_status(SERVICE_STOP_PENDING, NO_ERROR, 30000);
        ttn_http_stop(); /* accept-цикл проверяет флаг каждые 400 мс */
        if (g_worker)
            WaitForSingleObject(g_worker, 25000);
        ttn_logf("Служба: остановлена");
        report_status(SERVICE_STOPPED, NO_ERROR, 0);
        return NO_ERROR;

    case SERVICE_CONTROL_INTERROGATE:
        report_status(g_status.dwCurrentState, NO_ERROR, 0);
        return NO_ERROR;

    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

static void WINAPI service_main(DWORD argc, LPWSTR *argv)
{
    (void)argc;
    (void)argv;

    g_status_handle = RegisterServiceCtrlHandlerExW(g_service_name, service_ctrl, NULL);
    if (!g_status_handle) {
        ttn_logf("Служба: RegisterServiceCtrlHandlerEx не удался (код %lu)",
                 (unsigned long)GetLastError());
        return;
    }

    memset(&g_status, 0, sizeof(g_status));
    report_status(SERVICE_START_PENDING, NO_ERROR, 10000);

    g_worker = CreateThread(NULL, 0, worker_thread, NULL, 0, NULL);
    if (!g_worker) {
        report_status(SERVICE_STOPPED, GetLastError(), 0);
        return;
    }

    report_status(SERVICE_RUNNING, NO_ERROR, 0);
    ttn_logf("Служба: запущена под управлением SCM");
}

int ttn_service_supported(void)
{
    return 0;
}

int ttn_service_dispatch(ttn_service_run_fn run_server, const char *name)
{
    SERVICE_TABLE_ENTRYW table[2];

    g_run_server = run_server;

    /* Имя должно совпадать с тем, что зарегистрировано в SCM. */
    g_service_name[0] = L'\0';
    if (name && name[0])
        MultiByteToWideChar(CP_UTF8, 0, name, -1, g_service_name,
                            (int)(sizeof(g_service_name) / sizeof(WCHAR)));
    if (!g_service_name[0])
        wcscpy(g_service_name, L"ttn-web");

    table[0].lpServiceName = g_service_name;
    table[0].lpServiceProc = service_main;
    table[1].lpServiceName = NULL;
    table[1].lpServiceProc = NULL;

    if (!StartServiceCtrlDispatcherW(table))
        return (int)GetLastError();

    if (g_worker) {
        CloseHandle(g_worker);
        g_worker = NULL;
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Установка / удаление                                                    */
/* ---------------------------------------------------------------------- */

void ttn_service_error_text(int code, char *buf, size_t buf_len)
{
    DWORD n;

    if (!buf || buf_len == 0)
        return;
    buf[0] = '\0';

    n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, (DWORD)code, 0, buf, (DWORD)buf_len, NULL);
    if (n == 0) {
        snprintf(buf, buf_len, "код ошибки Windows %d", code);
        return;
    }
    while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == ' '))
        buf[--n] = '\0';
}

/* Полный путь к текущему exe. */
static int exe_path(char *buf, size_t buf_len)
{
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)buf_len);

    if (n == 0 || n >= (DWORD)buf_len)
        return -1;
    return 0;
}

/* Собрать binPath: "C:\path\ttn_web.exe" --service --port 8080 ... */
static int build_bin_path(const char *args, char *out, size_t out_len)
{
    char exe[1024];

    if (exe_path(exe, sizeof(exe)) != 0)
        return -1;
    if ((size_t)snprintf(out, out_len, "\"%s\" %s", exe, args ? args : "") >= out_len)
        return -1;
    return 0;
}

/* Разрешить перезапуск при падении: 5 с, 10 с, 30 с. */
static void set_recovery_actions(SC_HANDLE svc)
{
    SC_ACTION actions[3];
    SERVICE_FAILURE_ACTIONSW fail;

    actions[0].Type = SC_ACTION_RESTART;
    actions[0].Delay = 5000;
    actions[1].Type = SC_ACTION_RESTART;
    actions[1].Delay = 10000;
    actions[2].Type = SC_ACTION_RESTART;
    actions[2].Delay = 30000;

    memset(&fail, 0, sizeof(fail));
    fail.dwResetPeriod = 86400; /* сбрасывать счётчик раз в сутки */
    fail.cActions = 3;
    fail.lpsaActions = actions;

    ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &fail);
}

int ttn_service_exists(const char *svc_name)
{
    SC_HANDLE scm, svc;
    int found = -1;

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm)
        return -1;

    svc = OpenServiceA(scm, svc_name, SERVICE_QUERY_STATUS);
    if (svc) {
        found = 1;
        CloseServiceHandle(svc);
    } else if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) {
        found = 0;
    }

    CloseServiceHandle(scm);
    return found;
}

int ttn_service_install(const char *svc_name, const char *display_name,
                        const char *args, int start_now)
{
    SC_HANDLE scm = NULL;
    SC_HANDLE svc = NULL;
    char binpath[2048];
    int rc = 0;

    if (build_bin_path(args, binpath, sizeof(binpath)) != 0)
        return ERROR_INVALID_PARAMETER;

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm)
        return (int)GetLastError(); /* ERROR_ACCESS_DENIED без админа */

    svc = OpenServiceA(scm, svc_name, SERVICE_ALL_ACCESS);
    if (svc) {
        /* Служба уже есть — обновляем путь и тип запуска. */
        SERVICE_STATUS st;

        ControlService(svc, SERVICE_CONTROL_STOP, &st);
        if (!ChangeServiceConfigA(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START,
                                  SERVICE_NO_CHANGE, binpath, NULL, NULL, NULL,
                                  NULL, NULL, display_name))
            rc = (int)GetLastError();
    } else if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) {
        svc = CreateServiceA(scm, svc_name, display_name,
                             SERVICE_ALL_ACCESS,
                             SERVICE_WIN32_OWN_PROCESS,
                             SERVICE_AUTO_START, /* автозапуск */
                             SERVICE_ERROR_NORMAL,
                             binpath, NULL, NULL, NULL, NULL, NULL);
        if (!svc)
            rc = (int)GetLastError();
    } else {
        rc = (int)GetLastError();
    }

    if (rc == 0) {
        SERVICE_DESCRIPTIONA desc;
        desc.lpDescription =
            (LPSTR)"Заполнение ТТН в PDF через браузер (ttn-web). "
                   "Локальный HTTP-сервер, по умолчанию http://127.0.0.1:8080/";
        ChangeServiceConfig2A(svc, SERVICE_CONFIG_DESCRIPTION, &desc);
        set_recovery_actions(svc);

        if (start_now) {
            if (!StartServiceA(svc, 0, NULL)) {
                DWORD err = GetLastError();
                if (err != ERROR_SERVICE_ALREADY_RUNNING)
                    rc = (int)err;
            }
        }
    }

    if (svc)
        CloseServiceHandle(svc);
    if (scm)
        CloseServiceHandle(scm);
    return rc;
}

int ttn_service_uninstall(const char *svc_name)
{
    SC_HANDLE scm;
    SC_HANDLE svc;
    int rc = 0;

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm)
        return (int)GetLastError();

    svc = OpenServiceA(scm, svc_name, SERVICE_ALL_ACCESS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        return (err == ERROR_SERVICE_DOES_NOT_EXIST) ? 0 : (int)err;
    }

    {
        SERVICE_STATUS st;
        if (ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
            /* Ждём остановки до 20 секунд. */
            int i;
            for (i = 0; i < 100; i++) {
                SERVICE_STATUS_PROCESS sp;
                DWORD needed;

                if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                          (LPBYTE)&sp, sizeof(sp), &needed))
                    break;
                if (sp.dwCurrentState == SERVICE_STOPPED)
                    break;
                Sleep(200);
            }
        }
    }

    if (!DeleteService(svc))
        rc = (int)GetLastError();

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return rc;
}

#else /* POSIX — заглушки */

#include <stdio.h>

int ttn_service_supported(void)
{
    return -1;
}

int ttn_service_dispatch(ttn_service_run_fn run_server, const char *name)
{
    (void)run_server;
    (void)name;
    fprintf(stderr, "Служба Windows поддерживается только в Windows-сборке.\n");
    return 1;
}

int ttn_service_install(const char *svc_name, const char *display_name,
                        const char *args, int start_now)
{
    (void)svc_name;
    (void)display_name;
    (void)args;
    (void)start_now;
    return -1;
}

int ttn_service_uninstall(const char *svc_name)
{
    (void)svc_name;
    return -1;
}

int ttn_service_exists(const char *svc_name)
{
    (void)svc_name;
    return 0;
}

void ttn_service_error_text(int code, char *buf, size_t buf_len)
{
    (void)code;
    if (buf && buf_len)
        snprintf(buf, buf_len, "не поддерживается на этой платформе");
}

#endif /* _WIN32 */
