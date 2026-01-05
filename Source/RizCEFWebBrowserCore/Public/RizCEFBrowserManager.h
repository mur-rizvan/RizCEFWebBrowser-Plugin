// Copyright 2025 Riz. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RizCEFWebBrowserCore.h" // Для определения RIZCEFWEB_BROWSERCORE_API
#include "UObject/NoExportTypes.h"
#include "RizCEFIPCClient.h"
#include "RizCEFBrowserManager.generated.h"

// Forward declarations
class UTexture2D;
struct FRizCEFTextureInfo;

// UCLASS для Blueprint использования
UCLASS(BlueprintType)
class RIZCEFWEB_BROWSERCORE_API URizCEFBrowserManager : public UObject
{
	GENERATED_BODY()
	
public:
	URizCEFBrowserManager();
	virtual ~URizCEFBrowserManager();
	
	// Blueprint функции
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool Initialize(const FString& PipeName = TEXT("\\\\.\\pipe\\CEF_RenderService"));
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool CreateBrowser(int32 BrowserId, int32 Width = 1920, int32 Height = 1080, const FString& InitialUrl = TEXT(""));
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool LoadURL(int32 BrowserId, const FString& URL);
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool ExecuteJavaScript(int32 BrowserId, const FString& JavaScript);
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	UTexture2D* GetBrowserTexture(int32 BrowserId);
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	static bool IsRenderServiceRunning(const FString& PipeName = TEXT("\\\\.\\pipe\\CEF_RenderService"));
	
	// Создать или получить существующий экземпляр Browser Manager (Singleton pattern)
	// ВАЖНО: Переиспользует существующий экземпляр, если он валиден, чтобы избежать множественных IPC соединений
	UFUNCTION(BlueprintCallable, Category = "CEF Browser", meta = (CallInEditor = "true"))
	static URizCEFBrowserManager* CreateBrowserManager(UObject* WorldContextObject);
	
	// Получить существующий экземпляр (если есть)
	static URizCEFBrowserManager* GetBrowserManager();
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	void Shutdown();
	
	// Проверка инициализации
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool IsInitialized() const { return bInitialized; }
	
	// Blueprint события
	DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnFrameReadyDelegate, int32, BrowserId);
	
	UPROPERTY(BlueprintAssignable, Category = "CEF Browser")
	FOnFrameReadyDelegate OnFrameReady;
	
private:
	// Обработчики событий
	void HandleFrameReady(int32 BrowserId);
	
	// Получить обновлённую текстуру
	void UpdateBrowserTexture(int32 BrowserId);
	
	// ШАГ 5: Обработать ответ с текстурой
	void ProcessTextureResponse(int32 BrowserId, const struct FRizCEFTextureHandleResponse& Response);
	
	// ТЕСТОВЫЙ РЕЖИМ: Создать тестовую красную текстуру
	UTexture2D* CreateTestRedTexture(int32 Width, int32 Height);
	
	// Компоненты
	TSharedPtr<FRizCEFIPCClient> IPCClient;
	TSharedPtr<class FRizCEFTextureImporter> TextureImporter;
	
	// Состояние браузеров
	TMap<int32, TWeakObjectPtr<UTexture2D>> BrowserTextures;
	
	// Размеры браузеров (сохраняем локально при создании, чтобы не зависеть от ответов Render Service)
	TMap<int32, FIntPoint> BrowserDimensions;  // BrowserId -> (Width, Height)
	
	// Уже созданные браузеры (для защиты от повторного создания)
	TSet<int32> CreatedBrowsers;
	
	// Флаг инициализации
	bool bInitialized;
	
	// Критическая секция для потокобезопасности
	FCriticalSection ManagerCriticalSection;
	
	// Singleton instance (static weak pointer для переиспользования существующего экземпляра)
	static TWeakObjectPtr<URizCEFBrowserManager> SingletonInstance;
	static FCriticalSection SingletonCriticalSection;
};

