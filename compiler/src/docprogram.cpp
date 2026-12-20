// The second pass of geas doc over the module and the course, see
// docbuilder.hpp
#include <array>

#include "docbuilder.hpp"
#include "irbuild.hpp"

namespace geas::doc {

namespace {

struct Unit {
    std::int64_t milliseconds;
    std::string_view suffix;
};

constexpr auto durationUnits = std::to_array<Unit>({
    {86'400'000, "d"},
    {3'600'000, "h"},
    {60'000, "m"},
    {1'000, "s"},
    {1, "ms"},
});

std::string_view stepKind(CourseStepKind kind) {
    switch (kind) {
        case CourseStepKind::Call: return "call";
        case CourseStepKind::Await: return "await";
        case CourseStepKind::Sleep: return "sleep";
        case CourseStepKind::Select: return "select";
        case CourseStepKind::Together: return "together";
        case CourseStepKind::Fork: return "fork";
    }
    return "call";
}

// A call as written, its ? kept when the step carries one
std::string callText(const nav::TokenView& view, std::int64_t lo, std::int64_t hi,
                     bool hasQuestion) {
    std::string text = spanText(view, lo, hi);
    if (hasQuestion && !text.ends_with('?')) {
        text.push_back('?');
    }
    return text;
}

std::string armText(const IRContract& contract, const CourseWaitArm& arm) {
    if (arm.isTimeout) {
        return "timeout " + durationText(arm.milliseconds);
    }
    const std::size_t signal = arm.signal - contract.pledges.size();
    return "await " + (signal < contract.signals.size() ? contract.signals[signal].name : "?");
}

Step stepOf(const nav::TokenView& view, const IRContract& contract, const CourseStep& step) {
    Step out{step.number, std::string{stepKind(step.kind)}, {}, 0, step.withinMilliseconds, {}, {},
             std::nullopt};
    for (const CourseWaitArm& arm : step.arms) {
        out.arms.push_back(armText(contract, arm));
    }
    for (const CourseCall& call : step.calls) {
        out.calls.push_back(callText(view, call.lo, call.hi, call.hasQuestion));
    }
    if (step.kind == CourseStepKind::Call || step.kind == CourseStepKind::Await) {
        out.text = callText(view, step.lo, step.hi, step.hasQuestion);
    } else if (step.kind == CourseStepKind::Sleep) {
        out.text = "sleep " + spanText(view, step.lo, step.hi);
    } else {
        out.text = out.kind;
    }
    return out;
}

void fillTypes(const ModuleIR& ir, File& file) {
    for (Record& record : file.records) {
        const IRRecord* found = ir.record(record.name);
        for (const FieldSig& field : found == nullptr ? std::vector<FieldSig>{} : found->fields) {
            record.fields.push_back(Typed{field.name, ir.types.render(field.type)});
        }
    }
    for (Sum& sum : file.sums) {
        for (const IRSum& declared : ir.sums) {
            if (declared.name != sum.name) {
                continue;
            }
            for (const IRVariant& variant : declared.variants) {
                Variant out{variant.name, {}};
                for (const FieldSig& field : variant.fields) {
                    out.fields.push_back(Typed{field.name, ir.types.render(field.type)});
                }
                sum.variants.push_back(std::move(out));
            }
        }
    }
}

const ContractFacts* factsOf(const SourceFacts& facts, std::string_view name) {
    for (const ContractFacts& contract : facts.contracts) {
        if (contract.name == name) {
            return &contract;
        }
    }
    return nullptr;
}

// The opening comment stands right above the first declaration when no
// blank line parts them; it is the file's introduction, so the declaration
// does not repeat it
void dropIntroDoc(File& file) {
    const auto drop = [&](std::string& doc) {
        doc = doc == file.intro ? std::string{} : doc;
    };
    for (Record& record : file.records) {
        drop(record.doc);
    }
    for (Sum& sum : file.sums) {
        drop(sum.doc);
    }
    for (Attribute& attribute : file.attributes) {
        drop(attribute.doc);
    }
    for (Provisional& provisional : file.provisionals) {
        drop(provisional.doc);
    }
    for (Contract& contract : file.contracts) {
        drop(contract.doc);
    }
}

// The lane whose step range holds a step, none for a step of the course
std::optional<std::uint32_t> laneOf(const LoweredCourse& course, std::uint32_t step) {
    for (std::size_t i = 0; i < course.lanes.size(); ++i) {
        const CourseLane& lane = course.lanes[i];
        if (lane.firstStep != 0 && step >= lane.firstStep && step <= lane.lastStep) {
            return static_cast<std::uint32_t>(i);
        }
    }
    return std::nullopt;
}

}  // namespace

std::string durationText(std::int64_t milliseconds) {
    if (milliseconds <= 0) {
        return "0ms";
    }
    std::string out;
    std::int64_t left = milliseconds;
    for (const Unit& unit : durationUnits) {
        if (left >= unit.milliseconds) {
            out.append(std::to_string(left / unit.milliseconds)).append(unit.suffix);
            left %= unit.milliseconds;
        }
    }
    return out;
}

std::vector<nav::FileRange> rangesOf(const IRSource& source) {
    std::vector<nav::FileRange> ranges;
    for (const IRSourceFile& file : source.files) {
        ranges.push_back(nav::FileRange{file.base, file.length});
    }
    return ranges;
}

Course describeCourse(const ModuleIR& ir, const nav::TokenView& view, const IRContract& contract) {
    const std::vector<nav::FileRange> ranges = rangesOf(ir.source);
    const LoweredCourse& lowered = contract.course->lowered;
    Course out{lineAt(ir.source.text, ranges, contract.course->lo),
               docAt(view, contract.course->lo), {}, !lowered.lanes.empty()};
    for (const CourseStep& step : lowered.steps) {
        Step entry = stepOf(view, contract, step);
        const std::int64_t lo = step.lo >= 0 || step.calls.empty() ? step.lo
                                                                   : step.calls.front().lo;
        entry.line = lo >= 0 ? lineAt(ir.source.text, ranges, lo) : out.line;
        entry.lane = laneOf(lowered, step.number);
        out.steps.push_back(std::move(entry));
    }
    return out;
}

std::expected<File, std::vector<std::string>> documentProgram(std::string_view path) {
    auto checked = checkProgram(path);
    if (!checked) {
        return std::unexpected(std::move(checked.error()));
    }
    SourceFacts facts = collectFacts(*checked, path);
    const ModuleIR ir = buildIR(std::move(*checked));
    const nav::TokenView view{ir.source.text, rangesOf(ir.source)};
    File file = std::move(facts.file);
    fillTypes(ir, file);
    const std::int64_t rootEnd = facts.rootBase + facts.rootLength;
    for (const IRContract& contract : ir.contracts) {
        if (contract.lo < facts.rootBase || contract.lo >= rootEnd) {
            continue;
        }
        const ContractFacts* found = factsOf(facts, contract.name);
        file.contracts.push_back(
            describeContract(ir, view, contract, found == nullptr ? ContractFacts{} : *found));
    }
    dropIntroDoc(file);
    return file;
}

}  // namespace geas::doc
