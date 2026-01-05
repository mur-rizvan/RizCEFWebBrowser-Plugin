// Copyright 2025 Riz. All Rights Reserved.

#include "RizCEFWebBrowserWidget.h"
#include "RizCEFWebBrowserWidgetModule.h" // Для LogRizCEFWebBrowserWidget
#include "RizCEFBrowserManager.h" // Для URizCEFBrowserManager::CreateBrowserManager
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Slate/SlateBrushAsset.h"
#include "TimerManager.h"
#include "Engine/World.h"
#include "TextureResource.h"
#include "Async/Async.h"
#include "HAL/PlatformProcess.h"

URizCEFWebBrowserWidget::URizCEFWebBrowserWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
	, BrowserId(1)  // Изменено с 0 на 1 по умолчанию для соответствия Render Service
	, Width(1024)  // ТЕСТОВЫЙ РЕЖИМ: Используем размер тестовой текстуры
	, Height(768)  // ТЕСТОВЫЙ РЕЖИМ: Используем размер тестовой текстуры
	, BrowserManager(nullptr)
	, CurrentTexture(nullptr)
	, LastWidth(0)
	, LastHeight(0)
{
}

void URizCEFWebBrowserWidget::SynchronizeProperties()
{
	Super::SynchronizeProperties();
	
	// Автоматически создаём Browser Manager, если он не задан
	if (!BrowserManager)
	{
		UWorld* World = GetWorld();
		if (World)
		{
			BrowserManager = URizCEFBrowserManager::CreateBrowserManager(this);
			if (BrowserManager)
			{
				UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("Auto-created Browser Manager for widget"));
			}
		}
	}
	
	// ВАЖНО: НЕ пересоздаём браузер в SynchronizeProperties(), так как это вызывается при изменении свойств в редакторе
	// Пересоздание браузера должно происходить только через InitializeBrowser() или Resize()
	// Просто сохраняем размеры для отслеживания изменений
	if (LastWidth == 0 && LastHeight == 0)
	{
		// Первая инициализация - сохраняем размеры
		LastWidth = Width;
		LastHeight = Height;
	}
	
	// Обновляем размеры виджета
	if (SlateImage.IsValid())
	{
		// Размеры обновятся через RebuildWidget
	}
	
	// Обновляем текстуру (UpdateTexture() сам проверит режим Play)
	UpdateTexture();
}

void URizCEFWebBrowserWidget::ReleaseSlateResources(bool bReleaseChildren)
{
	Super::ReleaseSlateResources(bReleaseChildren);
	
	// Останавливаем таймер обновления
	UWorld* World = GetWorld();
	if (World && UpdateTimerHandle.IsValid())
	{
		World->GetTimerManager().ClearTimer(UpdateTimerHandle);
	}
	
	// Отписываемся от событий
	if (BrowserManager)
	{
		BrowserManager->OnFrameReady.RemoveDynamic(this, &URizCEFWebBrowserWidget::OnFrameReady);
	}
	
	SlateImage.Reset();
	Brush.Reset();
}

TSharedRef<SWidget> URizCEFWebBrowserWidget::RebuildWidget()
{
	// ВАЖНО: Проверяем валидность размеров (защита от крашей при Size to Content)
	int32 SafeWidth = FMath::Max(Width, 1);
	int32 SafeHeight = FMath::Max(Height, 1);
	
	// Создаём или обновляем brush
	if (!Brush.IsValid())
	{
		Brush = MakeShareable(new FSlateBrush());
		Brush->ImageSize = FVector2D(SafeWidth, SafeHeight);
		Brush->DrawAs = ESlateBrushDrawType::Image;
		Brush->TintColor = FLinearColor::White;
	}
	else
	{
		Brush->ImageSize = FVector2D(SafeWidth, SafeHeight);
	}
	
	// Обновляем текстуру при создании виджета
	UpdateTexture();
	
	// Создаём Slate Image для отображения текстуры
	SlateImage = SNew(SImage)
		.Image(Brush.Get());
	
	return SNew(SBox)
		.WidthOverride(SafeWidth)
		.HeightOverride(SafeHeight)
		[
			SlateImage.ToSharedRef()
		];
}

bool URizCEFWebBrowserWidget::InitializeBrowser()
{
	// ВАЖНО: При повторной инициализации сначала отписываемся от старого BrowserManager
	if (BrowserManager)
	{
		BrowserManager->OnFrameReady.RemoveDynamic(this, &URizCEFWebBrowserWidget::OnFrameReady);
		// BrowserManager может быть переиспользован, если он валиден, или создан заново через Initialize()
	}
	
	// Убеждаемся, что BrowserManager создан
	if (!BrowserManager)
	{
		UWorld* World = GetWorld();
		if (World)
		{
			BrowserManager = URizCEFBrowserManager::CreateBrowserManager(this);
		}
		
		if (!BrowserManager)
		{
			UE_LOG(LogRizCEFWebBrowserWidget, Error, TEXT("Failed to create Browser Manager"));
			return false;
		}
	}
	
	// Проверяем, что BrowserManager валиден (IsValid)
	if (!IsValid(BrowserManager))
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("BrowserManager is not valid, creating new one"));
		BrowserManager = nullptr;
		UWorld* World = GetWorld();
		if (World)
		{
			BrowserManager = URizCEFBrowserManager::CreateBrowserManager(this);
		}
		if (!BrowserManager)
		{
			UE_LOG(LogRizCEFWebBrowserWidget, Error, TEXT("Failed to create Browser Manager"));
			return false;
		}
	}
	
	// ТЕСТОВЫЙ РЕЖИМ: Не проверяем запущен ли Render Service
	// IPC полностью отключен, используем локальную тестовую текстуру
	
	// Инициализируем Browser Manager только если он еще не инициализирован
	// ВАЖНО: Не вызываем Initialize() если BrowserManager уже инициализирован,
	// чтобы избежать shutdown и потери всех браузеров при создании второго виджета
	if (!BrowserManager->IsInitialized())
	{
		if (!BrowserManager->Initialize())
		{
			UE_LOG(LogRizCEFWebBrowserWidget, Error, TEXT("Failed to initialize Browser Manager"));
			return false;
		}
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("Browser Manager already initialized, skipping Initialize() call"));
	}
	
	// ВАЖНО: Если URL пустой, передаем пустую строку в Render Service
	// Render Service сам решит, что использовать (TestPage.html по умолчанию)
	// Это позволяет UE явно указать, что нужен тестовый файл, вместо отправки дефолтного URL
	FString UrlToLoad = InitialURL;
	if (!BrowserManager->CreateBrowser(BrowserId, Width, Height, UrlToLoad))
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Error, TEXT("Failed to create browser"));
		return false;
	}
	
	UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("Browser initialized successfully: ID=%d, URL=%s, Size=%dx%d"), BrowserId, *UrlToLoad, Width, Height);
	
	// Сохраняем текущие размеры
	LastWidth = Width;
	LastHeight = Height;
	
	// Подписываемся на события готовности кадров
	// ВАЖНО: Удаляем старую подписку перед добавлением новой (для защиты от повторной инициализации)
	if (BrowserManager)
	{
		BrowserManager->OnFrameReady.RemoveDynamic(this, &URizCEFWebBrowserWidget::OnFrameReady);
		BrowserManager->OnFrameReady.AddDynamic(this, &URizCEFWebBrowserWidget::OnFrameReady);
	}
	
	// НЕ запускаем таймер для синхронного запроса текстуры - это может вызвать блокировку
	// Вместо этого полагаемся на события OnFrameReady от IPC клиента
	// Таймер используем только для обновления UI, если текстура уже получена
	
	// Обновляем текстуру после создания браузера (без запроса - просто обновляем UI)
	UpdateTexture();
	
	return true;
}

void URizCEFWebBrowserWidget::OnFrameReady(int32 InBrowserId)
{
	UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("OnFrameReady called for browser %d (widget BrowserId=%d)"), InBrowserId, BrowserId);
	if (InBrowserId == BrowserId)
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("OnFrameReady: Browser IDs match, calling UpdateTexture()"));
		UpdateTexture();
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("OnFrameReady: Browser ID mismatch (received %d, widget has %d)"), InBrowserId, BrowserId);
	}
}

void URizCEFWebBrowserWidget::LoadURL(const FString& URL)
{
	if (BrowserManager)
	{
		BrowserManager->LoadURL(BrowserId, URL);
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("Browser Manager not initialized. Call InitializeBrowser() first."));
	}
}

bool URizCEFWebBrowserWidget::ExecuteJavaScript(const FString& JavaScript)
{
	if (BrowserManager)
	{
		return BrowserManager->ExecuteJavaScript(BrowserId, JavaScript);
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("Browser Manager not initialized. Call InitializeBrowser() first."));
		return false;
	}
}

void URizCEFWebBrowserWidget::Resize(int32 NewWidth, int32 NewHeight)
{
	Width = NewWidth;
	Height = NewHeight;
	
	// Сохраняем новые размеры
	LastWidth = Width;
	LastHeight = Height;
	
	// ВАЖНО: Пересоздание браузера НЕ происходит автоматически - нужно перезапустить Render Service
	// и вызвать InitializeBrowser() с новыми размерами, или перезапустить Play
	UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("Resize called for browser %d to %dx%d. Browser will use new sizes on next InitializeBrowser() call. Restart Render Service and Play for changes to take effect."), 
		BrowserId, Width, Height);
	
	// Обновляем виджет
	if (TSharedPtr<SWidget> PinnedWidget = MyWidget.Pin())
	{
		PinnedWidget->Invalidate(EInvalidateWidget::Layout);
	}
	
	// Обновляем текстуру (UpdateTexture() сам проверит режим Play)
	UpdateTexture();
}

void URizCEFWebBrowserWidget::UpdateTexture()
{
	// UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture() called"));
	
	// ВАЖНО: Проверяем валидность размеров (защита от крашей при Size to Content)
	int32 SafeWidth = FMath::Max(Width, 1);
	int32 SafeHeight = FMath::Max(Height, 1);
	
	if (!Brush.IsValid())
	{
		// UE_LOG(LogRizCEFWebBrowserWidget, VeryVerbose, TEXT("UpdateTexture: Brush is not valid"));
		return;
	}
	
	// Если менеджер не задан, создаём тестовую текстуру для проверки отображения
	if (!BrowserManager)
	{
		// UE_LOG(LogRizCEFWebBrowserWidget, VeryVerbose, TEXT("UpdateTexture: BrowserManager is null, creating test texture"));
		// Создаём простую тестовую текстуру для проверки отображения (только если ещё не создана)
		// ВАЖНО: Проверяем валидность CurrentTexture перед вызовом GetSizeX/GetSizeY
		if (!CurrentTexture || !IsValid(CurrentTexture) || 
			(CurrentTexture->GetSizeX() != SafeWidth || CurrentTexture->GetSizeY() != SafeHeight))
		{
			// Освобождаем старую текстуру, если размер изменился
			if (CurrentTexture)
			{
				CurrentTexture->ReleaseResource();
				CurrentTexture = nullptr;
			}
			
			CurrentTexture = UTexture2D::CreateTransient(SafeWidth, SafeHeight, PF_B8G8R8A8);
			if (CurrentTexture)
			{
				CurrentTexture->SRGB = true; // Включаем SRGB для правильного отображения
				CurrentTexture->CompressionSettings = TextureCompressionSettings::TC_Default;
				CurrentTexture->MipGenSettings = TextureMipGenSettings::TMGS_NoMipmaps;
				CurrentTexture->Filter = TextureFilter::TF_Bilinear;
				CurrentTexture->NeverStream = true;
				
				// Инициализируем источник текстуры и заполняем цветными данными
				CurrentTexture->Source.Init(SafeWidth, SafeHeight, 1, 1, TSF_BGRA8);
				
				// Заполняем текстуру тестовыми данными (серый цвет)
				uint8* MipData = CurrentTexture->Source.LockMip(0);
				if (MipData)
				{
					const int32 BytesPerPixel = 4; // BGRA8
					const uint8 GrayValue = 128; // Серый цвет
					const int32 TotalBytes = SafeWidth * SafeHeight * BytesPerPixel;
					
					for (int32 i = 0; i < TotalBytes; i += BytesPerPixel)
					{
						MipData[i + 0] = GrayValue; // B
						MipData[i + 1] = GrayValue; // G
						MipData[i + 2] = GrayValue; // R
						MipData[i + 3] = 255;       // A (полная непрозрачность)
					}
					
					CurrentTexture->Source.UnlockMip(0);
				}
				
				CurrentTexture->UpdateResource();
				
				// Устанавливаем в brush
				Brush->SetResourceObject(CurrentTexture);
				Brush->DrawAs = ESlateBrushDrawType::Image;
				Brush->TintColor = FLinearColor::White;
				
				if (SlateImage.IsValid())
				{
					SlateImage->Invalidate(EInvalidateWidget::Paint);
				}
				UE_LOG(LogRizCEFWebBrowserWidget, Verbose, TEXT("Created test texture %dx%d (BrowserManager not yet initialized)"), SafeWidth, SafeHeight);
			}
		}
		else
		{
			// Если текстура уже существует, просто обновляем brush
			Brush->SetResourceObject(CurrentTexture);
			Brush->DrawAs = ESlateBrushDrawType::Image;
			Brush->TintColor = FLinearColor::White;
			
			if (SlateImage.IsValid())
			{
				SlateImage->Invalidate(EInvalidateWidget::Paint);
			}
		}
		return;
	}
	
	// ВАЖНО: Проверяем, что BrowserManager валиден
	if (!IsValid(BrowserManager))
	{
		UE_LOG(LogRizCEFWebBrowserWidget, VeryVerbose, TEXT("UpdateTexture: BrowserManager is not valid"));
		return;
	}
	
	// ВАЖНО: В режиме редактора (не Play) не пытаемся обращаться к BrowserManager->GetBrowserTexture()
	// Это может вызвать проблемы, так как IPC соединение может быть не инициализировано
	// В PIE режиме IsEditorWorld() может возвращать true, поэтому проверяем WorldType
	UWorld* World = GetWorld();
	bool bIsPlayMode = World && (World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::Game);
	UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture: World=%p, WorldType=%d, bIsPlayMode=%d"), 
		World, World ? (int32)World->WorldType : -1, bIsPlayMode ? 1 : 0);
	if (!bIsPlayMode)
	{
		// В редакторе просто используем тестовую текстуру (она уже создана выше при проверке !BrowserManager)
		// Но BrowserManager может существовать, поэтому создаем тестовую текстуру здесь тоже
		// ВАЖНО: Проверяем валидность CurrentTexture перед вызовом GetSizeX/GetSizeY
		if (!CurrentTexture || !IsValid(CurrentTexture) || 
			(CurrentTexture->GetSizeX() != SafeWidth || CurrentTexture->GetSizeY() != SafeHeight))
		{
			if (CurrentTexture)
			{
				CurrentTexture->ReleaseResource();
				CurrentTexture = nullptr;
			}
			
			CurrentTexture = UTexture2D::CreateTransient(SafeWidth, SafeHeight, PF_B8G8R8A8);
			if (CurrentTexture)
			{
				CurrentTexture->SRGB = true;
				CurrentTexture->CompressionSettings = TextureCompressionSettings::TC_Default;
				CurrentTexture->MipGenSettings = TextureMipGenSettings::TMGS_NoMipmaps;
				CurrentTexture->Filter = TextureFilter::TF_Bilinear;
				CurrentTexture->NeverStream = true;
				CurrentTexture->Source.Init(SafeWidth, SafeHeight, 1, 1, TSF_BGRA8);
				
				uint8* MipData = CurrentTexture->Source.LockMip(0);
				if (MipData)
				{
					const int32 BytesPerPixel = 4;
					const uint8 GrayValue = 128;
					const int32 TotalBytes = SafeWidth * SafeHeight * BytesPerPixel;
					for (int32 i = 0; i < TotalBytes; i += BytesPerPixel)
					{
						MipData[i + 0] = GrayValue;
						MipData[i + 1] = GrayValue;
						MipData[i + 2] = GrayValue;
						MipData[i + 3] = 255;
					}
					CurrentTexture->Source.UnlockMip(0);
				}
				
				CurrentTexture->UpdateResource();
				Brush->SetResourceObject(CurrentTexture);
				Brush->DrawAs = ESlateBrushDrawType::Image;
				Brush->TintColor = FLinearColor::White;
				
				if (SlateImage.IsValid())
				{
					SlateImage->Invalidate(EInvalidateWidget::Paint);
				}
			}
		}
		return;
	}
	
	// Получаем текстуру от менеджера (только в Play режиме)
	UTexture2D* NewTexture = BrowserManager->GetBrowserTexture(BrowserId);
	
	if (!NewTexture)
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("UpdateTexture: No texture available for browser %d (may not be ready yet)"), BrowserId);
		return;
	}
	
	if (NewTexture == CurrentTexture)
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture: Texture unchanged for browser %d (same pointer %p)"), BrowserId, NewTexture);
		// ВАЖНО: Даже если текстура та же, нужно обновить brush, так как данные могли измениться!
		// Просто пропускаем установку нового указателя, но обновляем brush
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture: Got NEW texture for browser %d: %dx%d (old=%p, new=%p)"), 
			BrowserId, NewTexture->GetSizeX(), NewTexture->GetSizeY(), CurrentTexture, NewTexture);
		// Сохраняем ссылку на текстуру
		CurrentTexture = NewTexture;
	}
	
	// ВАЖНО: Всегда обновляем brush, даже если текстура та же, так как данные могли измениться!
	// Обновляем brush - текстура инициализируется на Render Thread, если еще не готова
	if (Brush.IsValid())
	{
		// ВАЖНО: SetResourceObject должен быть вызван на Game Thread (это метод Slate)
		UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture: Setting texture in brush (texture=%p, size=%dx%d)"), 
			CurrentTexture, CurrentTexture ? CurrentTexture->GetSizeX() : 0, CurrentTexture ? CurrentTexture->GetSizeY() : 0);
		Brush->SetResourceObject(CurrentTexture);
		Brush->DrawAs = ESlateBrushDrawType::Image;
		Brush->TintColor = FLinearColor::White;
		
		// Принудительно обновляем Slate
		if (SlateImage.IsValid())
		{
			UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture: Invalidating SlateImage for repaint"));
			SlateImage->Invalidate(EInvalidateWidget::Paint);
		}
		else
		{
			UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("UpdateTexture: SlateImage is not valid, cannot invalidate"));
		}
		
		UE_LOG(LogRizCEFWebBrowserWidget, Log, TEXT("UpdateTexture: Texture set in brush for browser %d: %dx%d"), 
			BrowserId, CurrentTexture ? CurrentTexture->GetSizeX() : 0, CurrentTexture ? CurrentTexture->GetSizeY() : 0);
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowserWidget, Warning, TEXT("UpdateTexture: Brush is not valid, cannot set texture"));
	}
}

