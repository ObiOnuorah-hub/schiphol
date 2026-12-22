#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Widget.h"
#include "OperatorPanel.generated.h"

class UOperatorSubsystem;
class SOperatorPanel;

/** Holds the panel's Slate content (SOperatorPanel) in the UMG tree. */
UCLASS()
class ATCOPERATOR_API UOperatorPanelHost : public UWidget
{
	GENERATED_BODY()

public:
	TWeakObjectPtr<UOperatorSubsystem> Operator;
	TSharedPtr<SOperatorPanel> Panel;
	int32 PendingSection = 0;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;
};

/**
 * The operator / instructor panel (UMG, on the monitor only, never in the headset): nine sections (scenarios, weather & time,
 * runways, aircraft & traffic, aircraft info, instructor events, easter eggs, VR tools, save & settings), a status bar and
 * the last messages. It is refreshed when something changes (UOperatorSubsystem::Refresh), never every frame. Its buttons
 * never take the keyboard, so the operator's keys keep working; typing in a field blocks them until Enter or Escape.
 */
UCLASS()
class ATCOPERATOR_API UOperatorPanel : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override;

	void SetOperator(UOperatorSubsystem* InOperator);
	void ShowSection(int32 Section);
	/** The texts and lists of the panel from the operator's state now. */
	void Refresh();
	/** The status line as shown (tests). */
	FString GetStatusText() const;

private:
	UPROPERTY(Transient)
	TObjectPtr<UOperatorPanelHost> Host;

	TWeakObjectPtr<UOperatorSubsystem> Operator;
	int32 PendingSection = 0;
};
