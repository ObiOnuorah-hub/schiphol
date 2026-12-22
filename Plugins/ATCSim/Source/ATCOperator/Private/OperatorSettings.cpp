#include "OperatorSettings.h"

UATCOperatorSettings::UATCOperatorSettings()
{
	CategoryName = TEXT("Plugins");
	SectionName = TEXT("ATC Operator");
}

TArray<FOperatorKeyBinding> UATCOperatorSettings::GetBindings() const
{
	return Bindings.Num() > 0 ? Bindings : ATCOperator::DefaultBindings();
}
