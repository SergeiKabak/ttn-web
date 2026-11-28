/*
 * ttn_service.h — работа со службой Windows (SCM).
 *
 * Настоящая служба, а не «запуск exe через планировщик»: процесс сам
 * регистрируется в Service Control Manager, сообщает статус, принимает
 * команды STOP/SHUTDOWN и корректно останавливает HTTP-сервер.
 *
 * На Linux/macOS функции-заглушки возвращают ошибку «не поддерживается»
 * (там для фона используется --background / systemd).
 */

#ifndef TTN_SERVICE_H
#define TTN_SERVICE_H

/* 0 — службы Windows поддерживаются, -1 — нет (POSIX). */
int ttn_service_supported(void);

/*
 * Запустить сервер под управлением SCM. Вызывается из main() при --service.
 * run_server — функция, которая запускает HTTP-сервер и блокируется до
 * остановки (возвращает код выхода). Блокируется до остановки службы.
 */
typedef int (*ttn_service_run_fn)(void);

/* name — имя службы, под которым она зарегистрирована в SCM (должно совпадать
 * с тем, что попало в binPath при установке). */
int ttn_service_dispatch(ttn_service_run_fn run_server, const char *name);

/*
 * Установить/обновить службу с автозапуском.
 * svc_name     — короткое имя (например "ttn-web");
 * display_name — отображаемое имя в services.msc;
 * args         — аргументы запуска (например "--service --port 8080 ...");
 * start_now    — 1, чтобы сразу запустить.
 * Возвращает 0 при успехе, иначе код ошибки Windows (Win32).
 */
int ttn_service_install(const char *svc_name, const char *display_name,
                        const char *args, int start_now);

/* Остановить (если запущена) и удалить службу. 0 = успех. */
int ttn_service_uninstall(const char *svc_name);

/* 1 — служба установлена, 0 — нет, -1 — ошибка. */
int ttn_service_exists(const char *svc_name);

/* Текст последней ошибки Win32 (для сообщений пользователю). */
void ttn_service_error_text(int code, char *buf, size_t buf_len);

#endif /* TTN_SERVICE_H */
