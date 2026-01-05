# Как проверить, запущен ли CEF Render Service

## Способ 1: Через код (Blueprint/C++)

В Blueprint или C++ используйте функцию `IsRenderServiceRunning` из `URizCEFBrowserManager`:

### Blueprint:
1. Получите ссылку на `URizCEFBrowserManager`
2. Вызовите функцию `Is Render Service Running`
3. Функция вернёт `true`, если сервис запущен, и `false`, если нет

### C++:
```cpp
bool bIsRunning = URizCEFBrowserManager::IsRenderServiceRunning();
if (bIsRunning)
{
    UE_LOG(LogTemp, Log, TEXT("CEF Render Service is running"));
}
else
{
    UE_LOG(LogTemp, Warning, TEXT("CEF Render Service is NOT running"));
}
```

## Способ 2: Через Диспетчер задач (Task Manager)

1. Откройте **Диспетчер задач** (Ctrl+Shift+Esc)
2. Перейдите на вкладку **"Процессы"** или **"Подробности"**
3. Найдите процесс **`RenderService.exe`**
4. Если процесс есть в списке - сервис запущен

## Способ 3: Через командную строку

Откройте PowerShell или CMD и выполните:

```powershell
Get-Process -Name "RenderService" -ErrorAction SilentlyContinue
```

Если процесс найден - сервис запущен.

Или:

```cmd
tasklist | findstr RenderService
```

## Способ 4: Проверка Named Pipe

CEF Render Service создаёт Named Pipe с именем `\\.\pipe\CEF_RenderService`.

Можно проверить через PowerShell:

```powershell
$pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'CEF_RenderService', [System.IO.Pipes.PipeDirection]::InOut, [System.IO.Pipes.PipeOptions]::None, [System.Security.Principal.TokenImpersonationLevel]::Impersonation)
try {
    $pipe.Connect(100)  # Пытаемся подключиться с таймаутом 100мс
    Write-Host "CEF Render Service is running"
    $pipe.Close()
} catch {
    Write-Host "CEF Render Service is NOT running"
}
```

## Способ 5: Проверка лог-файла

CEF Render Service создаёт лог-файл `RenderService.log` в папке, где находится `RenderService.exe`.

Если файл существует и постоянно обновляется - сервис запущен.

## Где находится CEF Render Service?

По умолчанию:
- Путь к exe: `D:\Unreal Projects\VRExpPluginExample_5_7\Temp\CEF_RenderService\bin\x64\Release\RenderService.exe`
- Или там, где вы скомпилировали проект

## Как запустить CEF Render Service?

1. Откройте папку с `RenderService.exe`
2. Запустите `RenderService.exe`
3. В консоли должно появиться сообщение о запуске IPC сервера
4. Проверьте лог-файл `RenderService.log` для подтверждения

## Важно

- CEF Render Service должен быть запущен **до** запуска Unreal Engine, если вы хотите использовать браузеры
- Если сервис не запущен, плагин не сможет подключиться и создавать браузеры
- В логах Unreal Engine вы увидите ошибки подключения, если сервис не запущен

