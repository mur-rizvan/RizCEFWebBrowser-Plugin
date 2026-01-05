# Инструкции по компиляции RizCEFWebBrowser

## Способ 1: Через Unreal Editor (Рекомендуется)

1. Откройте проект в Unreal Engine 5.7:
   - Запустите Unreal Engine 5.7
   - Откройте проект `VRExpPluginExample_5_7.uproject`
   - При запросе на перекомпиляцию модулей нажмите **"Yes"**

2. Дождитесь завершения компиляции:
   - Статус компиляции будет отображаться в Output Log
   - При успешной компиляции плагин будет загружен автоматически

## Способ 2: Через Visual Studio

1. Сгенерируйте файлы проекта:
   - Правой кнопкой на `VRExpPluginExample_5_7.uproject`
   - Выберите **"Generate Visual Studio project files"**

2. Откройте решение:
   - Откройте `VRExpPluginExample_5_7.sln` в Visual Studio

3. Скомпилируйте:
   - Build → Build Solution (или нажмите F7)
   - Выберите конфигурацию **Development Editor**

## Способ 3: Через командную строку (Unreal Build Tool)

```powershell
# Найдите путь к UE 5.7 (обычно в C:\Program Files\Epic Games\UE_5.7)
$UEPath = "C:\Program Files\Epic Games\UE_5.7"

# Перейдите в директорию проекта
cd "D:\Unreal Projects\VRExpPluginExample_5_7"

# Запустите компиляцию
& "$UEPath\Engine\Build\BatchFiles\Build.bat" UnrealEditor Win64 Development "D:\Unreal Projects\VRExpPluginExample_5_7\VRExpPluginExample_5_7.uproject" -WaitMutex
```

## Возможные проблемы при компиляции

### Ошибка: "RHICreateTexture2DFromResource is not a member"
**Решение**: Метод может иметь другое имя в UE 5.7. Нужно будет адаптировать код в `RizCEFTextureImporter.cpp`.

### Ошибка: "Cannot open include file: 'D3D11RHIPrivate.h'"
**Решение**: Убедитесь, что модуль `D3D11RHI` добавлен в зависимости в `RizCEFWebBrowserTexture.Build.cs`.

### Ошибка: "Unresolved external symbol"
**Решение**: Проверьте, что все необходимые библиотеки добавлены в `PublicSystemLibraries` в Build.cs файлах.

## После успешной компиляции

1. Плагин должен появиться в списке плагинов UE Editor
2. Убедитесь, что плагин включен: Edit → Plugins → Riz CEF Web Browser
3. Перезапустите Editor для применения изменений

