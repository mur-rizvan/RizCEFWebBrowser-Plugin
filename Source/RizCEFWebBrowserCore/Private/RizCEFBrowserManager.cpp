// Copyright 2025 Riz. All Rights Reserved.

#include "RizCEFBrowserManager.h"
#include "Engine/Texture2D.h"
#include "RizCEFWebBrowserCore.h"
#include "RizCEFTextureImporter.h"
#include "RizCEFIPCMessage.h"
#include "RizCEFIPCClient.h"
#include "Windows/WindowsHWrapper.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Async/Async.h"
#include "CoreGlobals.h"

// Статические члены для Singleton pattern
TWeakObjectPtr<URizCEFBrowserManager> URizCEFBrowserManager::SingletonInstance;
FCriticalSection URizCEFBrowserManager::SingletonCriticalSection;

URizCEFBrowserManager::URizCEFBrowserManager()
	: bInitialized(false)
{
}

URizCEFBrowserManager::~URizCEFBrowserManager()
{
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("~URizCEFBrowserManager() - destructor called"));
	Shutdown();
	
	// Очищаем singleton reference при уничтожении объекта
	{
		FScopeLock SingletonLock(&SingletonCriticalSection);
		if (SingletonInstance.Get() == this)
		{
			SingletonInstance.Reset();
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("~URizCEFBrowserManager() - Cleared singleton instance reference"));
		}
	}
}

bool URizCEFBrowserManager::Initialize(const FString& PipeName)
{
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Initialize() called (current state: initialized=%s, IPCClient valid=%s)"), 
		bInitialized ? TEXT("YES") : TEXT("NO"),
		IPCClient.IsValid() ? TEXT("YES") : TEXT("NO"));
	
	// Если уже инициализирован, сначала делаем shutdown для очистки ресурсов
	if (bInitialized)
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Initialize() called when already initialized, shutting down first..."));
		Shutdown(); // Shutdown() сам берет блокировку, поэтому вызываем без блокировки
		// Даём немного времени на завершение shutdown
		FPlatformProcess::Sleep(0.1f);
	}
	
	FScopeLock Lock(&ManagerCriticalSection);
	
	// Проверяем ещё раз после shutdown (на случай если что-то пошло не так)
	if (bInitialized)
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Initialize() - still initialized after Shutdown(), forcing cleanup"));
		bInitialized = false;
		IPCClient.Reset();
		TextureImporter.Reset();
		BrowserTextures.Empty();
		CreatedBrowsers.Empty();
	}
	
	// ВАЖНО: Всегда очищаем CreatedBrowsers при реинициализации (даже если bInitialized уже false)
	// Это позволяет заново создавать браузеры при переиспользовании singleton
	CreatedBrowsers.Empty();
	BrowserTextures.Empty();
	BrowserDimensions.Empty();
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Initialize() - Cleared CreatedBrowsers and BrowserTextures for reinitialization"));
	
	// Убеждаемся, что все ресурсы очищены перед созданием новых
	if (IPCClient.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Initialize() - IPCClient still valid, forcing reset"));
		IPCClient.Reset();
	}
	if (TextureImporter.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Initialize() - TextureImporter still valid, forcing reset"));
		// ВАЖНО: Очищаем кэш текстур перед сбросом TextureImporter
		// Это предотвращает утечку ресурсов и проблемы с невалидными ссылками
		// TextureCache очистится в деструкторе, но лучше сделать это явно
		TextureImporter.Reset();
	}
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Initialize() - Creating new IPC client and texture importer..."));
	
	// ШАГ 3: Включаем подключение к IPC, отправку команд И получение ответов
	// Создаём IPC клиент
	IPCClient = MakeShared<FRizCEFIPCClient>();
	
	// Создаём импортер текстур
	TextureImporter = MakeShared<FRizCEFTextureImporter>();
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Initialize() - Attempting to connect to IPC pipe: %s"), *PipeName);
	
	// Подключаемся к сервису
	if (!IPCClient->Connect(PipeName))
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Failed to connect to CEF Render Service"));
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("TEST MODE: Continuing without IPC connection - will use test red texture"));
		// В тестовом режиме продолжаем работу даже без подключения
		// IPC не подключен, но bInitialized установим в true для работы в тестовом режиме
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Connected to IPC successfully!"));
		
		// ВАЖНО: Даём фоновому потоку немного времени на запуск перед отправкой команд
		// Это особенно важно при повторных подключениях
		FPlatformProcess::Sleep(0.05f); // 50мс задержка
		
		// ШАГ 3: Отправляем Init команду и ждем ответ
		if (IPCClient->SendInit())
		{
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: CMD_INIT completed successfully"));
		}
		else
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("STEP 3: CMD_INIT failed (no response or error)"));
		}
	}
	
	// ШАГ 4: Подписываемся на события OnFrameReady от IPC клиента
	// Фоновый поток теперь работает с правильной синхронизацией
	// В тестовом режиме (без IPC) подписка не нужна, события имитируются напрямую
	if (IPCClient && IPCClient->IsConnected())
	{
		IPCClient->OnFrameReady.BindUObject(this, &URizCEFBrowserManager::HandleFrameReady);
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 4: Subscribed to OnFrameReady events"));
	}
	
	bInitialized = true;
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Browser Manager initialized (TEST MODE: IPC=%s)"), 
		(IPCClient && IPCClient->IsConnected()) ? TEXT("CONNECTED") : TEXT("DISCONNECTED"));
	
	return true;
}

UTexture2D* URizCEFBrowserManager::CreateTestRedTexture(int32 Width, int32 Height)
{
	// ВАЖНО: Эта функция должна вызываться только на Game Thread
	if (!IsInGameThread())
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("CreateTestRedTexture: Called from non-Game Thread!"));
		return nullptr;
	}
	
	// Проверяем валидность размеров
	int32 SafeWidth = FMath::Max(Width, 1);
	int32 SafeHeight = FMath::Max(Height, 1);
	
	// Создаём тестовую красную текстуру
	UTexture2D* TestTexture = UTexture2D::CreateTransient(SafeWidth, SafeHeight, PF_B8G8R8A8);
	if (!TestTexture)
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("CreateTestRedTexture: Failed to create transient texture"));
		return nullptr;
	}
	
	// Настраиваем параметры текстуры
	TestTexture->SRGB = true;
	TestTexture->CompressionSettings = TextureCompressionSettings::TC_Default;
	TestTexture->MipGenSettings = TextureMipGenSettings::TMGS_NoMipmaps;
	TestTexture->Filter = TextureFilter::TF_Bilinear;
	TestTexture->NeverStream = true;
	
	// Инициализируем Source и заполняем красным цветом
	TestTexture->Source.Init(SafeWidth, SafeHeight, 1, 1, TSF_BGRA8);
	
	uint8* MipData = TestTexture->Source.LockMip(0);
	if (MipData)
	{
		const int32 BytesPerPixel = 4; // BGRA8
		const int32 TotalBytes = SafeWidth * SafeHeight * BytesPerPixel;
		
		// Заполняем текстуру красным цветом (B=0, G=0, R=255, A=255)
		for (int32 i = 0; i < TotalBytes; i += BytesPerPixel)
		{
			MipData[i + 0] = 0;     // B
			MipData[i + 1] = 0;     // G
			MipData[i + 2] = 255;   // R
			MipData[i + 3] = 255;   // A
		}
		
		TestTexture->Source.UnlockMip(0);
	}
	
	TestTexture->UpdateResource();
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("CreateTestRedTexture: Created red test texture %dx%d"), SafeWidth, SafeHeight);
	
	return TestTexture;
}

bool URizCEFBrowserManager::CreateBrowser(int32 BrowserId, int32 Width, int32 Height, const FString& InitialUrl)
{
	if (!bInitialized)
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Manager not initialized"));
		return false;
	}
	
	// Проверяем, создан ли уже браузер (нужно проверить ДО блокировки, чтобы избежать deadlock)
	bool bBrowserAlreadyCreated = false;
	{
		FScopeLock Lock(&ManagerCriticalSection);
		bBrowserAlreadyCreated = CreatedBrowsers.Contains(BrowserId);
	}
	
	if (bBrowserAlreadyCreated)
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Browser %d already created in this session. Skipping CMD_CREATE_BROWSER, but requesting texture update."), BrowserId);
		// Браузер уже создан в этой сессии, но убеждаемся, что размеры сохранены
		{
			FScopeLock Lock(&ManagerCriticalSection);
			if (!BrowserDimensions.Contains(BrowserId))
			{
				// Размеры не сохранены - сохраняем их сейчас
				BrowserDimensions.Add(BrowserId, FIntPoint(Width, Height));
				UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Browser %d dimensions saved: %dx%d"), BrowserId, Width, Height);
			}
		}
		// Запрашиваем обновление текстуры
		// UpdateBrowserTexture() не требует блокировки ManagerCriticalSection
		UpdateBrowserTexture(BrowserId);
		return true; // Браузер уже создан, возвращаем успех
	}
	
	FScopeLock Lock(&ManagerCriticalSection);
	
	// ВАЖНО: Если URL пустой, передаем пустую строку в Render Service
	// Render Service сам решит, что использовать (TestPage.html по умолчанию)
	// Это позволяет UE явно указать, что нужен тестовый файл, вместо отправки дефолтного URL
	FString UrlToLoad = InitialUrl;
	
	// ТЕСТОВЫЙ РЕЖИМ: Если IPC не подключен, создаём тестовую красную текстуру
	if (!IPCClient.IsValid() || !IPCClient->IsConnected())
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("TEST MODE: IPC not connected, creating test red texture for browser %d: %dx%d"), BrowserId, Width, Height);
		
		// Сохраняем размеры локально
		BrowserDimensions.Add(BrowserId, FIntPoint(Width, Height));
		
		// Создаём тестовую красную текстуру
		UTexture2D* TestTexture = CreateTestRedTexture(Width, Height);
		if (!TestTexture)
		{
			UE_LOG(LogRizCEFWebBrowser, Error, TEXT("TEST MODE: Failed to create test red texture for browser %d"), BrowserId);
			return false;
		}
		
		// Сохраняем текстуру в BrowserTextures
		BrowserTextures.Add(BrowserId, TestTexture);
		
		// Помечаем браузер как созданный
		CreatedBrowsers.Add(BrowserId);
		
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("TEST MODE: Browser %d created with test red texture %dx%d"), BrowserId, Width, Height);
		
		// Имитируем EVENT_FRAME_READY - вызываем OnFrameReady через небольшой таймаут,
		// чтобы текстура успела инициализироваться
		AsyncTask(ENamedThreads::GameThread, [this, BrowserId]()
		{
			// Небольшая задержка для инициализации текстуры
			FPlatformProcess::Sleep(0.05f);
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("TEST MODE: Simulating EVENT_FRAME_READY for browser %d"), BrowserId);
			HandleFrameReady(BrowserId);
		});
		
		return true;
	}
	
	// ШАГ 3: Отправляем команду CreateBrowser и ждем ответ
	// URL, Width и Height передаются ТОЛЬКО ОДИН РАЗ при создании браузера
	if (IPCClient->SendCreateBrowser(BrowserId, Width, Height, UrlToLoad))
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: CMD_CREATE_BROWSER completed successfully for browser %d: %dx%d, URL=%s"), BrowserId, Width, Height, *UrlToLoad);
		// Сохраняем размеры локально, чтобы не зависеть от ответов Render Service
		BrowserDimensions.Add(BrowserId, FIntPoint(Width, Height));
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("STEP 3: CMD_CREATE_BROWSER failed for browser %d (no response or error)"), BrowserId);
		return false;
	}
	
	// Помечаем браузер как созданный
	CreatedBrowsers.Add(BrowserId);
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Browser %d created: %dx%d, URL=%s (these parameters will not change during session)"), BrowserId, Width, Height, *UrlToLoad);
	
	// ШАГ 5: НЕ запрашиваем текстуру сразу после создания браузера
	// Браузер создается асинхронно, URL загружается асинхронно, и первый кадр рендерится асинхронно
	// Вместо этого полагаемся на EVENT_FRAME_READY от Render Service, который будет отправлен
	// после того, как браузер отрендерит первый кадр
	// UpdateBrowserTexture будет вызван автоматически при получении EVENT_FRAME_READY через HandleFrameReady
	
	return true;
}

bool URizCEFBrowserManager::LoadURL(int32 BrowserId, const FString& URL)
{
	// ТЕСТОВЫЙ РЕЖИМ: IPC отключен
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("TEST MODE: LoadURL called (ignored, IPC disabled)"));
	return true;
}

bool URizCEFBrowserManager::ExecuteJavaScript(int32 BrowserId, const FString& JavaScript)
{
	if (!IPCClient.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("ExecuteJavaScript: IPCClient is invalid"));
		return false;
	}
	
	if (!IPCClient->IsConnected())
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("ExecuteJavaScript: IPCClient not connected"));
		return false;
	}
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ExecuteJavaScript: Executing JavaScript for browser %d"), BrowserId);
	return IPCClient->SendExecuteJavaScript(BrowserId, JavaScript);
}

UTexture2D* URizCEFBrowserManager::GetBrowserTexture(int32 BrowserId)
{
	FScopeLock Lock(&ManagerCriticalSection);
	
	// ШАГ 5: Возвращаем текстуру из BrowserTextures, если она есть
	if (TWeakObjectPtr<UTexture2D>* TexturePtr = BrowserTextures.Find(BrowserId))
	{
		if (TexturePtr->IsValid())
		{
			UTexture2D* Texture = TexturePtr->Get();
			if (Texture)
			{
				UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("GetBrowserTexture: Returning texture for browser %d: %p (%dx%d)"), 
					BrowserId, Texture, Texture->GetSizeX(), Texture->GetSizeY());
				return Texture;
			}
			else
			{
				UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("GetBrowserTexture: Texture for browser %d is valid but Get() returned nullptr"), BrowserId);
			}
		}
		else
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("GetBrowserTexture: Texture for browser %d exists but is not valid (was garbage collected?)"), BrowserId);
		}
	}
	
	// Если текстуры нет, возвращаем nullptr - это нормально, текстура может ещё не загрузиться
	UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("STEP 5: GetBrowserTexture - no texture available for browser %d (may not be loaded yet)"), BrowserId);
	
	return nullptr;
}

void URizCEFBrowserManager::UpdateBrowserTexture(int32 BrowserId)
{
	// UE_LOG(LogRizCEFWebBrowser, Log, TEXT("UpdateBrowserTexture() called for browser %d"), BrowserId);
	
	// ТЕСТОВЫЙ РЕЖИМ: Если IPC не подключен, текстура уже создана в CreateBrowser()
	if (!IPCClient.IsValid() || !IPCClient->IsConnected())
	{
		UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("UpdateBrowserTexture - TEST MODE: IPC not connected, texture already created in CreateBrowser()"));
		return;
	}
	
	// УПРОЩЕННЫЙ ПРОТОКОЛ: UE только принимает данные, не отправляет команды
	// Render Service автоматически отправляет handle после EVENT_FRAME_READY
	// Просто проверяем, есть ли handle в кэше
	if (!TextureImporter.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("UpdateBrowserTexture - TextureImporter is invalid, skipping"));
		return;
	}
	
	// Проверяем, есть ли handle в кэше (он был отправлен автоматически после EVENT_FRAME_READY)
	FRizCEFTextureHandleResponse Response;
	if (IPCClient->GetLastTextureResponse(BrowserId, Response))
	{
		UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("UpdateBrowserTexture: Found cached texture handle, processing for browser %d"), BrowserId);
		ProcessTextureResponse(BrowserId, Response);
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("UpdateBrowserTexture: Texture handle not ready yet for browser %d (waiting for EVENT_FRAME_READY + handle)"), BrowserId);
	}
}

void URizCEFBrowserManager::ProcessTextureResponse(int32 BrowserId, const FRizCEFTextureHandleResponse& Response)
{
	if (!TextureImporter.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 5: TextureImporter is invalid"));
		return;
	}
	
	// Получаем размеры из локального хранилища (не доверяем данным из Render Service из-за возможной коррупции)
	FIntPoint StoredDimensions;
	bool bDimensionsFound = false;
	{
		FScopeLock Lock(&ManagerCriticalSection);
		FIntPoint* FoundDimensions = BrowserDimensions.Find(BrowserId);
		if (FoundDimensions)
		{
			StoredDimensions = *FoundDimensions;
			bDimensionsFound = true;
		}
	}
	
	// Если размеры не найдены в локальном хранилище, пробуем восстановить их из существующей текстуры
	if (!bDimensionsFound)
	{
		FScopeLock Lock(&ManagerCriticalSection);
		TWeakObjectPtr<UTexture2D>* ExistingTexturePtr = BrowserTextures.Find(BrowserId);
		if (ExistingTexturePtr && ExistingTexturePtr->IsValid())
		{
			UTexture2D* ExistingTexture = ExistingTexturePtr->Get();
			if (ExistingTexture)
			{
				StoredDimensions.X = ExistingTexture->GetSizeX();
				StoredDimensions.Y = ExistingTexture->GetSizeY();
				bDimensionsFound = true;
				// Сохраняем восстановленные размеры для будущего использования
				BrowserDimensions.Add(BrowserId, StoredDimensions);
				UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ProcessTextureResponse: Browser %d dimensions restored from existing texture: %dx%d"), 
					BrowserId, StoredDimensions.X, StoredDimensions.Y);
			}
		}
	}
	
	// Если размеры все еще не найдены, используем дефолтные (1024x768)
	if (!bDimensionsFound)
	{
		StoredDimensions = FIntPoint(1024, 768);
		{
			FScopeLock Lock(&ManagerCriticalSection);
			BrowserDimensions.Add(BrowserId, StoredDimensions);
		}
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ProcessTextureResponse: Browser %d dimensions not found, using default: %dx%d"), 
			BrowserId, StoredDimensions.X, StoredDimensions.Y);
	}
	
	// UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ProcessTextureResponse: browser=%d, width=%d, height=%d, format=%u, handle=%p"), 
	// 	BrowserId, StoredDimensions.X, StoredDimensions.Y, Response.Format, Response.TextureHandle);
	
	// Конвертируем FRizCEFTextureHandleResponse в FRizCEFTextureInfo
	// ВАЖНО: Используем размеры из локального хранилища, а не из ответа Render Service
	FRizCEFTextureInfo TextureInfo;
	TextureInfo.SharedHandle = Response.TextureHandle;
	TextureInfo.Width = StoredDimensions.X;
	TextureInfo.Height = StoredDimensions.Y;
	TextureInfo.Format = FRizCEFTextureImporter::ConvertPixelFormat(Response.Format);
	TextureInfo.FrameId = Response.FrameId;
	TextureInfo.bHasAlpha = Response.bHasAlpha;
	TextureInfo.bIsSRGB = true; // CEF обычно использует SRGB
	
	// UE_LOG(LogRizCEFWebBrowser, Log, TEXT("  Converted TextureInfo: width=%d, height=%d, format=%d, handle=%p"), 
	// 	TextureInfo.Width, TextureInfo.Height, (int32)TextureInfo.Format, TextureInfo.SharedHandle);
	
	// ВАЖНО: ImportSharedTexture сам проверяет кэш и обновляет существующую текстуру
	// Но для новой текстуры UpdateSharedTexture может вернуть false, если текстура ещё не инициализирована
	// Поэтому мы всегда вызываем ImportSharedTexture, и если текстура уже существует, она будет обновлена
	
	// Импортируем или обновляем текстуру
	UTexture2D* Texture = TextureImporter->ImportSharedTexture(TextureInfo);
	if (Texture)
	{
		// Сохраняем текстуру (заменяем старую, если была)
		{
			FScopeLock Lock(&ManagerCriticalSection);
			BrowserTextures.Add(BrowserId, Texture);
		}
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ProcessTextureResponse: Saved texture for browser %d: %dx%d (handle=%p, texture=%p)"), 
			BrowserId, Texture->GetSizeX(), Texture->GetSizeY(), TextureInfo.SharedHandle, Texture);
		// UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 6: Imported/Updated texture for browser %d: %dx%d (handle=%p)"), 
		// 	BrowserId, Response.Width, Response.Height, Response.TextureHandle);
		
		// ВАЖНО: Если текстура уже существовала и инициализирована, ImportSharedTexture уже вызвал UpdateSharedTexture
		// Но если текстура новая, UpdateSharedTexture мог вернуть false (текстура ещё не инициализирована)
		// В этом случае попробуем обновить её сейчас, если она уже инициализирована
		if (Texture->GetResource() && Texture->GetResource()->IsInitialized())
		{
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ProcessTextureResponse: Texture is initialized, calling UpdateSharedTexture"));
			bool bUpdateSuccess = TextureImporter->UpdateSharedTexture(Texture, TextureInfo);
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ProcessTextureResponse: UpdateSharedTexture returned %s"), bUpdateSuccess ? TEXT("true") : TEXT("false"));
		}
		else
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ProcessTextureResponse: Texture not initialized yet (resource=%p, initialized=%s), UpdateSharedTexture will be called on next frame"), 
				Texture->GetResource(), Texture->GetResource() ? (Texture->GetResource()->IsInitialized() ? TEXT("true") : TEXT("false")) : TEXT("null"));
		}
		
		// Уведомляем виджет о новом кадре через Blueprint событие
		// Это вызовет UpdateTexture в виджете
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ProcessTextureResponse: Broadcasting OnFrameReady for browser %d"), BrowserId);
		OnFrameReady.Broadcast(BrowserId);
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ProcessTextureResponse: OnFrameReady.Broadcast completed for browser %d"), BrowserId);
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("STEP 6: Failed to import texture for browser %d"), BrowserId);
	}
}

void URizCEFBrowserManager::HandleFrameReady(int32 BrowserId)
{
	// ВАЖНО: HandleFrameReady вызывается из фонового потока (Run() в FRizCEFIPCClient)
	// ProcessTextureResponse и ImportSharedTexture должны выполняться на Game Thread
	// Поэтому переносим всю обработку на Game Thread через AsyncTask
	
	if (!IsInGameThread())
	{
		AsyncTask(ENamedThreads::GameThread, [this, BrowserId]()
		{
			HandleFrameReady(BrowserId);
		});
		return;
	}
	
	// Теперь мы на Game Thread - выполняем обработку
	// УПРОЩЕННЫЙ ПРОТОКОЛ: Render Service автоматически отправляет EVENT_FRAME_READY + handle текстуры
	// UE только принимает данные, не отправляет команды
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("HandleFrameReady called for browser %d"), BrowserId);
	
	// ТЕСТОВЫЙ РЕЖИМ: Если IPC не подключен, текстура уже создана в CreateBrowser()
	// Просто вызываем Blueprint событие для обновления виджета
	if (!IPCClient.IsValid() || !IPCClient->IsConnected())
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("TEST MODE: HandleFrameReady - texture already created, broadcasting OnFrameReady for browser %d"), BrowserId);
		OnFrameReady.Broadcast(BrowserId);
		return;
	}
	
	// УПРОЩЕННЫЙ ПРОТОКОЛ: Render Service автоматически отправляет handle после EVENT_FRAME_READY
	// Просто проверяем кэш и обрабатываем handle, если он есть
	if (IPCClient->IsConnected())
	{
		FRizCEFTextureHandleResponse Response;
		if (IPCClient->GetLastTextureResponse(BrowserId, Response))
		{
			// Есть сохраненный handle - обрабатываем его
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("HandleFrameReady: Processing cached texture handle 0x%p for browser %d"), Response.TextureHandle, BrowserId);
			ProcessTextureResponse(BrowserId, Response);
		}
		else
		{
			// Handle еще не получен - это нормально, он придет в следующем сообщении
			// Попробуем подождать немного и проверить еще раз (race condition между EVENT_FRAME_READY и RESPONSE_TEXTURE_HANDLE)
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("HandleFrameReady: Texture handle not ready yet for browser %d (will wait and check again)"), BrowserId);
			
			// Даем небольшую задержку и проверяем еще раз
			AsyncTask(ENamedThreads::GameThread, [this, BrowserId]()
			{
				FPlatformProcess::Sleep(0.01f); // 10ms задержка
				FRizCEFTextureHandleResponse Response;
				if (IPCClient.IsValid() && IPCClient->IsConnected() && IPCClient->GetLastTextureResponse(BrowserId, Response))
				{
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("HandleFrameReady: Retry successful - processing texture handle 0x%p for browser %d"), Response.TextureHandle, BrowserId);
					ProcessTextureResponse(BrowserId, Response);
				}
				else
				{
					UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("HandleFrameReady: Retry failed - texture handle still not available for browser %d"), BrowserId);
				}
			});
		}
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("HandleFrameReady - IPCClient not valid or not connected"));
	}
	
	// Blueprint событие будет вызвано после успешной обработки текстуры в ProcessTextureResponse
}

bool URizCEFBrowserManager::IsRenderServiceRunning(const FString& PipeName)
{
	// Пытаемся открыть Named Pipe для проверки доступности
	HANDLE TestHandle = CreateFile(
		*PipeName,
		GENERIC_READ | GENERIC_WRITE,
		0,
		nullptr,
		OPEN_EXISTING,
		0,
		nullptr
	);
	
	if (TestHandle != INVALID_HANDLE_VALUE)
	{
		CloseHandle(TestHandle);
		return true;
	}
	
	DWORD LastError = GetLastError();
	// ERROR_PIPE_BUSY означает, что pipe существует, но занят - это нормально
	// ERROR_FILE_NOT_FOUND означает, что pipe не существует (сервис не запущен)
	if (LastError == ERROR_PIPE_BUSY)
	{
		return true; // Pipe существует, сервис запущен
	}
	
	// ERROR_FILE_NOT_FOUND или другие ошибки - сервис не запущен
	return false;
}

URizCEFBrowserManager* URizCEFBrowserManager::GetBrowserManager()
{
	FScopeLock Lock(&SingletonCriticalSection);
	
	// Проверяем, существует ли валидный экземпляр
	if (SingletonInstance.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("GetBrowserManager: Returning existing singleton instance"));
		return SingletonInstance.Get();
	}
	
	return nullptr;
}

URizCEFBrowserManager* URizCEFBrowserManager::CreateBrowserManager(UObject* WorldContextObject)
{
	if (!WorldContextObject)
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("CreateBrowserManager: WorldContextObject is null"));
		return nullptr;
	}
	
	// СИНГЛТОН: Проверяем, существует ли уже валидный экземпляр
	{
		FScopeLock Lock(&SingletonCriticalSection);
		if (SingletonInstance.IsValid())
		{
			URizCEFBrowserManager* ExistingManager = SingletonInstance.Get();
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("CreateBrowserManager: Reusing existing singleton instance (initialized: %s, IPCClient valid: %s)"), 
				ExistingManager->bInitialized ? TEXT("YES") : TEXT("NO"),
				ExistingManager->IPCClient.IsValid() ? TEXT("YES") : TEXT("NO"));
			
			// ВАЖНО: Если экземпляр shutdown'нут, нужно его реинициализировать
			// Но не делаем это здесь - пусть вызывающий код вызовет Initialize() явно
			// Initialize() должен быть вызван после CreateBrowserManager()
			return ExistingManager;
		}
		else
		{
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("CreateBrowserManager: No existing singleton instance, creating new one"));
		}
	}
	
	UWorld* World = GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::LogAndReturnNull);
	if (!World)
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("CreateBrowserManager: Failed to get World from WorldContextObject"));
		return nullptr;
	}
	
	// Создаём новый экземпляр Browser Manager
	URizCEFBrowserManager* Manager = NewObject<URizCEFBrowserManager>(WorldContextObject);
	if (Manager)
	{
		// Сохраняем как singleton
		{
			FScopeLock Lock(&SingletonCriticalSection);
			SingletonInstance = Manager;
		}
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Browser Manager singleton instance created successfully"));
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Failed to create Browser Manager instance"));
	}
	
	return Manager;
}

void URizCEFBrowserManager::Shutdown()
{
	FScopeLock Lock(&ManagerCriticalSection);
	
	// Защита от повторного вызова
	if (!bInitialized)
	{
		UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("Shutdown() called but already shutdown"));
		return;
	}
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Shutdown() called - disconnecting IPC and cleaning up resources"));
	
	bInitialized = false;
	
	// ВАЖНО: НЕ очищаем singleton reference здесь!
	// Singleton должен оставаться валидным, чтобы при следующем запуске переиспользовать этот же экземпляр
	// Очистка singleton reference произойдет только при уничтожении объекта (деструктор)
	// Это позволяет переиспользовать экземпляр и реинициализировать его через Initialize()
	
	if (IPCClient.IsValid())
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Shutting down Browser Manager and disconnecting from IPC..."));
		
		// ВАЖНО: Отменяем подписку ПЕРЕД Disconnect, чтобы callback больше не вызывался из фонового потока
		IPCClient->OnFrameReady.Unbind();
		
		// Отправляем команду Shutdown (если подключены)
		if (IPCClient->IsConnected())
		{
			IPCClient->SendShutdown();
			// Даём немного времени на отправку команды
			FPlatformProcess::Sleep(0.05f);
		}
		
		// Отключаемся от IPC (это также вызовет Stop() внутри Disconnect())
		IPCClient->Disconnect();
		
		// Явно сбрасываем shared pointer после Disconnect()
		IPCClient.Reset();
		
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Browser Manager disconnected from IPC"));
	}
	
	// Явно очищаем TextureImporter
	if (TextureImporter.IsValid())
	{
		// ВАЖНО: Сбрасываем TextureImporter перед очисткой BrowserTextures
		// Это гарантирует, что все ресурсы текстур будут освобождены
		// TextureCache в TextureImporter будет очищен в его деструкторе
		// D3D11 device будет освобождён системой автоматически при завершении процесса
		TextureImporter.Reset();
	}
	
	// Очищаем текстуры и список созданных браузеров
	// ВАЖНО: Очищаем BrowserTextures ПОСЛЕ сброса TextureImporter,
	// чтобы избежать доступа к невалидным ресурсам через TWeakObjectPtr
	BrowserTextures.Empty();
	CreatedBrowsers.Empty();
	
	// Очищаем Blueprint delegate (все подписки)
	OnFrameReady.Clear();
	
	// ВАЖНО: НЕ очищаем singleton reference здесь!
	// Singleton должен оставаться валидным, чтобы при следующем запуске переиспользовать этот же экземпляр
	// Очистка singleton reference произойдет только при уничтожении объекта (деструктор)
	// Это позволяет переиспользовать экземпляр и реинициализировать его через Initialize()
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("CEF Browser Manager shutdown complete (singleton instance preserved for reuse)"));
}

