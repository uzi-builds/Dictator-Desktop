# Разработка клиента

[Dictator](../README.md) / Сборка и тесты

## Что редактировать

| Задача | Исходники |
| :--- | :--- |
| Окно Win32 и запуск WebView2 | [main.cpp](../main.cpp), [resource.rc](../resource.rc) |
| Чат, UltraCode, Obsidian Prism | [index.html](../web/index.html), [ultracode.html](../web/ultracode.html), [obsidian-prism.html](../web/obsidian-prism.html) |
| Работа с документами и каталог плагинов | [file-support.js](../web/file-support.js), [plugin-catalog.js](../web/plugin-catalog.js) |
| Профили и вход | [desktop_profile_security.h](../desktop_profile_security.h), [site_account.h](../site_account.h) |
| Действия агента и разрешения | [agent_runtime.h](../agent_runtime.h), [local_action.h](../local_action.h), [disk_action.h](../disk_action.h) |
| Обновления клиента и окно установки | [update.h](../update.h), [update_prompt.h](../update_prompt.h), [release.json](../release.json) |

## Локальная сборка

В Windows x64 установите Visual Studio 2022 с компонентами «Разработка классических приложений на C++», Windows SDK, PowerShell 7, Node.js 22.13+ и npm. Для запуска нужен WebView2 Runtime. Выполняйте команды в корне проекта.

```powershell
npm ci
.\build.ps1 -RebuildStyles
```

[Скрипт сборки](../build.ps1) восстанавливает загрузчик WebView2 из NuGet при необходимости и [проверяет SHA-256](../scripts/restore-loader.ps1). В первый раз понадобятся сеть и доступ к реестру npm. Готовая пара файлов находится в `dist/`: `Dictator.exe` и `WebView2Loader.dll`.

- Правьте **UltraCode** в `web/ultracode.html`, а не во встроенной копии в `web/index.html`. Сборка синхронизирует её и реестр иконок. Проверьте получившийся diff: в `index.html` есть и самостоятельный код клиента.
- Меняли стили или классы Tailwind? Оставьте `-RebuildStyles`. Для повторной сборки с уже готовыми стилями достаточно `.\build.ps1`.
- Поле `version` в `release.json` задаёт версию для пользователя. Поле `build` отличает обновления с одинаковым номером версии. Не редактируйте сгенерированный `release_version.h` вручную.

## Проверки

Для быстрого теста входа нужен только Node.js. Сценарий имитирует двойной клик, поздний ответ восстановления сессии и возврат из браузера без реальной авторизации.

```powershell
node tests/login-singleflight.cjs
```

Для нативных тестов нужен тот же набор инструментов C++, что и для сборки. Запускайте их в отдельном тестовом профиле Windows.

```powershell
.\tests\run-native.ps1
.\tests\run-profiles.ps1
```

Для интерфейса установите Google Chrome в стандартный каталог Windows. Сценарии используют Playwright Core и тестовые данные. Они не подтверждают работу реальных подписок.

```powershell
npm run test:ui
node tests/ultracode-smoke.cjs
npm run test:prism
```

## Установщик

Установите Inno Setup 6 с русским языковым пакетом. Отдельно восстановите встроенный OpenCode и запустите [сборку установщика](../installer/build-installer.ps1).

```powershell
npm ci --prefix opencode/runtime
.\installer\build-installer.ps1
```

Для установщика со встроенным WebView2 Runtime x64 добавьте параметр `-Offline`. Это относится к установке, а не к подготовке дистрибутива: для получения компонентов Microsoft может понадобиться сеть. Результат в `installer/Output/` не публикуется автоматически. Подпись и выпуск выполняются отдельно.

Сохраняйте уведомления об авторских правах в [deps](../deps/), [licenses](../licenses/) и [web/vendor](../web/vendor/).
