// Copyright 2025 Riz. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RizCEFWebBrowserWidgetModule.h" // Для определения RIZCEFWEB_BROWSERWIDGET_API
#include "Components/Widget.h"
#include "RizCEFBrowserManager.h"
#include "RizCEFWebBrowserWidget.generated.h"

UCLASS()
class RIZCEFWEB_BROWSERWIDGET_API URizCEFWebBrowserWidget : public UWidget
{
	GENERATED_BODY()
	
public:
	URizCEFWebBrowserWidget(const FObjectInitializer& ObjectInitializer);
	
	// UWidget interface
	virtual void SynchronizeProperties() override;
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;
	virtual TSharedRef<SWidget> RebuildWidget() override;
	
	// Blueprint функции
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool InitializeBrowser();
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	void LoadURL(const FString& URL);
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	bool ExecuteJavaScript(const FString& JavaScript);
	
	UFUNCTION(BlueprintCallable, Category = "CEF Browser")
	void Resize(int32 Width, int32 Height);
	
	// Свойства
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CEF Browser", meta = (ClampMin = "0"))
	int32 BrowserId;
	
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CEF Browser")
	FString InitialURL;
	
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CEF Browser", meta = (ClampMin = "1"))
	int32 Width;
	
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CEF Browser", meta = (ClampMin = "1"))
	int32 Height;
	
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CEF Browser")
	URizCEFBrowserManager* BrowserManager;
	
protected:
	// Обновление текстуры
	void UpdateTexture();
	
	// Обработчик события готовности кадра от Browser Manager
	UFUNCTION()
	void OnFrameReady(int32 InBrowserId);
	
	// Таймер для обновления
	FTimerHandle UpdateTimerHandle;
	
	// Текущая текстура
	UPROPERTY()
	UTexture2D* CurrentTexture;
	
	// Сохраненные размеры для отслеживания изменений
	int32 LastWidth;
	int32 LastHeight;
	
	// Slate brush для отображения
	TSharedPtr<FSlateBrush> Brush;
	
	// Slate widget
	TSharedPtr<class SImage> SlateImage;
};

