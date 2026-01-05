# RizCEFWebBrowser Plugin

Unreal Engine 5.7 плагин для отображения HTML контента через Chromium Embedded Framework (CEF) в виджетах UMG.

## 🎉 Статус

✅ **ПЛАГИН РАБОТАЕТ!** HTML контент успешно отображается и анимируется в Unreal Engine виджетах.

## Описание

Плагин обеспечивает интеграцию CEF Render Service с Unreal Engine через Named Pipes IPC и D3D11 shared textures. HTML контент рендерится во внешнем процессе CEF Render Service и отображается в UE виджете через shared D3D11 текстуры.

## Структура плагина

```
RizCEFWebBrowser/
├── Source/
│   ├── RizCEFWebBrowserCore/      # IPC клиент и менеджер браузеров
│   ├── RizCEFWebBrowserTexture/   # Импорт D3D11 shared textures
│   └── RizCEFWebBrowserWidget/    # UMG виджет для отображения
├── COMPILATION_INSTRUCTIONS.md     # Инструкции по компиляции
├── HOW_TO_CHECK_RENDER_SERVICE.md  # Как проверить запуск Render Service
└── README.md                       # Этот файл
```

## Требования

- **Unreal Engine 5.7**
- **Windows 10/11 x64**
- **DirectX 11** совместимая GPU
- **CEF Render Service** должен быть запущен (см. `Temp/CEF_RenderService/README.md`)

## Быстрый старт

### 1. Запустите CEF Render Service

CEF Render Service должен быть запущен **до** запуска Unreal Engine:

```powershell
cd "Temp\CEF_RenderService\bin\x64\Release"
.\RenderService.exe
```

### 2. Компиляция плагина

Плагин автоматически компилируется при открытии проекта в Unreal Engine. Если нужно перекомпилировать вручную:

- Откройте проект в UE 5.7
- При запросе на перекомпиляцию нажмите **"Yes"**
- Или смотрите `COMPILATION_INSTRUCTIONS.md` для других способов

### 3. Использование в Blueprint/C++

#### Blueprint

1. Создайте Widget Blueprint
2. Добавьте виджет `Riz CEF Web Browser Widget`
3. Установите URL (например, `http://127.0.0.1:6081`)
4. Установите размер виджета (например, 1024x768)

#### C++

```cpp
#include "RizCEFWebBrowserWidget.h"

// В вашем виджете
URizCEFWebBrowserWidget* BrowserWidget = CreateWidget<URizCEFWebBrowserWidget>(GetWorld(), URizCEFWebBrowserWidget::StaticClass());
BrowserWidget->SetBrowserURL(TEXT("http://127.0.0.1:6081"));
BrowserWidget->SetBrowserSize(1024, 768);
```

## Архитектура

### Компоненты

1. **RizCEFWebBrowserCore**
   - `FRizCEFIPCClient` - IPC клиент для связи с Render Service через Named Pipes
   - `URizCEFBrowserManager` - Singleton менеджер браузеров, управляет созданием и обновлением текстур

2. **RizCEFWebBrowserTexture**
   - `FRizCEFTextureImporter` - Импортирует D3D11 shared textures из Render Service в UE

3. **RizCEFWebBrowserWidget**
   - `URizCEFWebBrowserWidget` - UMG виджет для отображения текстуры браузера

### Поток данных

```
CEF Render Service → IPC (Named Pipes) → UE Plugin → Shared D3D11 Texture → UMG Widget
```

1. CEF Render Service рендерит HTML в D3D11 shared texture
2. UE плагин запрашивает handle текстуры через IPC
3. Плагин открывает shared texture через D3D11 `OpenSharedResource()`
4. Данные копируются в RHI texture через `RHIUpdateTexture2D()`
5. Текстура отображается в UMG виджете

## IPC Протокол

### Named Pipe
- **Имя:** `\\.\pipe\CEF_RenderService`

### Команды

- `CMD_INIT` - Инициализация соединения
- `CMD_CREATE_BROWSER` - Создание браузера (размер, URL)
- `CMD_GET_FRAME_TEXTURE` - Получение handle текстуры текущего кадра
- `CMD_LOAD_URL` - Загрузка нового URL
- `CMD_SHUTDOWN` - Завершение работы

### События

- `EVENT_FRAME_READY` - Новый кадр готов для отображения

## Важные особенности

### Thread Safety

- Все операции с текстурами выполняются на **Game Thread**
- IPC операции выполняются в **фоновом потоке**
- Обновление текстур выполняется асинхронно на **Render Thread**

### Singleton Pattern

`URizCEFBrowserManager` использует Singleton pattern для предотвращения множественных IPC соединений при повторных запусках Play in Editor.

### Resource Management

- Текстуры автоматически очищаются при Shutdown
- D3D11 device кэшируется для оптимизации
- Shared textures переиспользуются при обновлении кадров

## Известные ограничения

- Поддерживается только **D3D11** RHI (хотя код работает и на D3D12)
- Требуется запущенный **CEF Render Service** перед использованием
- **Важно:** После изменения **Width** или **Height** в виджете необходимо **перезапустить Render Service** для корректной работы с новыми размерами

## Troubleshooting

### Виджет серый/зелёный

- Убедитесь, что CEF Render Service запущен
- Проверьте логи UE на наличие ошибок подключения
- Проверьте, что URL доступен (например, `http://127.0.0.1:6081`)

### После изменения размеров виджета (Width/Height)

**Важно:** После изменения **Width** или **Height** в виджете необходимо:
1. Остановить Render Service (закройте окно или нажмите Ctrl+C)
2. Перезапустить Render Service
3. Перезапустить Play в Editor в Unreal Engine

Это необходимо, так как размеры браузера фиксируются при создании и передаются в Render Service при первом создании браузера. Изменение размеров в редакторе требует пересоздания браузера с новыми размерами, что требует перезапуска Render Service.

### Текстура не обновляется

- Проверьте, что Render Service отправляет `EVENT_FRAME_READY` события
- Проверьте логи Render Service (`RenderService.log`)
- Убедитесь, что браузер был создан успешно (`CMD_CREATE_BROWSER`)

### Краш при запуске

- Убедитесь, что все DLL CEF скопированы в папку Render Service
- Проверьте права доступа к Named Pipe
- Проверьте логи на наличие ошибок инициализации

## Дополнительная документация

- `COMPILATION_INSTRUCTIONS.md` - Подробные инструкции по компиляции
- `HOW_TO_CHECK_RENDER_SERVICE.md` - Как проверить работу Render Service
- `Temp/CEF_RenderService/README.md` - Документация Render Service

## Лицензия

Copyright 2025 Riz. All Rights Reserved.

