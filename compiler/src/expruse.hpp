// What an expression turned out to be, beyond its type, as the checker
// settled it. The checker's side tables and the contract IR both carry one
// per expression
#pragma once

#include <cstdint>

namespace geas {

// None covers every expression whose syntax already says it all
enum class ExprUse : std::uint8_t {
    None,
    Local,
    Vow,
    VariantValue,
    PriorInstance,
    ClauseCall,
    VariantCall,
    CoursePledgeCall,
    LenCall,
    NowCall,
    SignCall,
    ResumeCall,
    InstancePledgeCall,
    InstanceSignalCall,
    InstanceBuiltinCall,
    PledgeValueCall,
    StoreCall,
    InstanceVow,
    InstancePledgeValue,
    RecordField,
    PriorVow,
};

}  // namespace geas
