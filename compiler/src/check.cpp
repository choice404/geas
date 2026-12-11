// The front end driver, see check.hpp
#include "check.hpp"

#include <utility>

#include "checker.hpp"
#include "hash.hpp"
#include "reqsolve.hpp"

namespace geas {

namespace {

std::vector<FileFault> locateAll(const Program& program,
                                 const std::vector<Diagnostic>& diagnostics) {
    std::vector<FileFault> located;
    for (const Diagnostic& diagnostic : diagnostics) {
        located.push_back(locateProgramDiagnostic(program, diagnostic));
    }
    return located;
}

// A fault with no span, laid on the root file
FileFault unlocated(std::string_view rootPath, std::string message) {
    return FileFault{std::string{rootPath}, Diagnostic{0, 0, message}, false, message};
}

}  // namespace

std::expected<CheckedProgram, std::vector<FileFault>> checkProgramFaults(
    std::string_view rootPath, const SourceOverlay* overlay) {
    CheckedProgram checked;
    checked.program = loadProgram(rootPath, overlay);
    if (!checked.program.isOk) {
        return std::unexpected(std::move(checked.program.loadFaults));
    }
    checked.resolved = resolveProgram(checked.program);
    if (!checked.resolved.diagnostics.empty()) {
        return std::unexpected(locateAll(checked.program, checked.resolved.diagnostics));
    }
    std::vector<Diagnostic> diagnostics;
    TypeLowering lowering{checked.program.ast, checked.resolved, checked.types, diagnostics};
    checked.sigs = buildSigs(checked.program, checked.types, lowering, diagnostics);
    checked.tables = Checker{checked.program, checked.resolved, checked.sigs,
                             checked.types,   lowering,         diagnostics}
                         .run();
    solveRequirements(checked.program.ast, diagnostics);
    if (!diagnostics.empty()) {
        return std::unexpected(locateAll(checked.program, diagnostics));
    }
    checked.contracts =
        buildContractShapes(checked.program, checked.sigs, checked.types, checked.tables);
    const auto lowered = lowerCourses(checked);
    if (!lowered) {
        return std::unexpected(std::vector<FileFault>{unlocated(rootPath, lowered.error())});
    }
    const std::vector<Diagnostic> courseFaults = checkAmendCourses(checked);
    if (!courseFaults.empty()) {
        return std::unexpected(locateAll(checked.program, courseFaults));
    }
    return checked;
}

PartialProgram checkProgramPartial(std::string_view rootPath, const SourceOverlay* overlay) {
    PartialProgram partial;
    CheckedProgram& checked = partial.checked;
    checked.program = loadProgram(rootPath, overlay);
    if (!checked.program.isOk) {
        return partial;
    }
    checked.resolved = resolveProgram(checked.program);
    partial.isResolved = true;
    if (!checked.resolved.diagnostics.empty()) {
        return partial;
    }
    std::vector<Diagnostic> diagnostics;
    TypeLowering lowering{checked.program.ast, checked.resolved, checked.types, diagnostics};
    checked.sigs = buildSigs(checked.program, checked.types, lowering, diagnostics);
    checked.tables = Checker{checked.program, checked.resolved, checked.sigs,
                             checked.types,   lowering,         diagnostics}
                         .run();
    partial.isTyped = true;
    return partial;
}

std::expected<CheckedProgram, std::vector<std::string>> checkProgram(std::string_view rootPath) {
    auto checked = checkProgramFaults(rootPath, nullptr);
    if (checked) {
        return std::move(*checked);
    }
    std::vector<std::string> rendered;
    for (FileFault& fault : checked.error()) {
        rendered.push_back(std::move(fault.rendered));
    }
    return std::unexpected(std::move(rendered));
}

}  // namespace geas
