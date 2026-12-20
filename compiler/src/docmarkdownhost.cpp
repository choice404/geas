// The course, amends, and host name sections of geas doc's Markdown, see
// docmarkdown.hpp
#include "docmarkdown.hpp"

namespace geas::doc {

namespace {

// What one step does: its operation, a select's arms, a together's calls
std::string operationOf(const Step& step) {
    if (!step.arms.empty()) {
        return codeList(step.arms);
    }
    if (!step.calls.empty()) {
        return codeList(step.calls);
    }
    return code(step.text);
}

void renderSteps(Markdown& out, const Contract& contract) {
    if (!contract.course) {
        return;
    }
    out.heading(3, "Course");
    out.paragraph(contract.course->doc);
    out.paragraph("Written at line " + std::to_string(contract.course->line) +
                  ". Steps are numbered the way `geas_course_info` reports them, in the order "
                  "they are written.");
    const bool hasFork = contract.course->hasFork;
    if (hasFork) {
        out.paragraph("A step with a lane runs in that branch of its fork, the lanes numbered "
                      "across the course in the order they are written.");
    }
    std::vector<std::vector<std::string>> rows;
    for (const Step& step : contract.course->steps) {
        std::string operation = operationOf(step);
        if (step.withinMilliseconds && step.kind == "await" && step.text.find("within") ==
                                                                   std::string::npos) {
            operation.append(", within ").append(code(durationText(*step.withinMilliseconds)));
        }
        std::vector<std::string> row{std::to_string(step.number), step.kind, operation,
                                     std::to_string(step.line)};
        if (hasFork) {
            row.insert(row.begin() + 2, step.lane ? std::to_string(*step.lane) : "");
        }
        rows.push_back(std::move(row));
    }
    if (hasFork) {
        out.table({"Step", "Kind", "Lane", "Operation", "Line"}, rows);
    } else {
        out.table({"Step", "Kind", "Operation", "Line"}, rows);
    }
    if (rows.empty()) {
        out.paragraph("The course has no steps.");
    }
}

void renderAmends(Markdown& out, const Contract& contract) {
    if (contract.amends.empty()) {
        return;
    }
    out.heading(3, "Amends");
    for (const Amends& amends : contract.amends) {
        out.heading(4, "From version " + std::to_string(amends.version));
        std::vector<std::string> items;
        for (const std::string& item : amends.items) {
            items.push_back(code(item));
        }
        out.bullets(items);
        out.paragraph("Written at line " + std::to_string(amends.line) + ".");
    }
}

void renderHostNames(Markdown& out, const Contract& contract) {
    out.heading(3, "Host names");
    if (contract.isInternal) {
        out.paragraph("An internal contract stays inside its package, so no host signs it and "
                      "no header names it.");
        return;
    }
    std::vector<std::vector<std::string>> rows{
        {"Shape hash", code(contract.shapeHash)},
    };
    if (contract.courseHash) {
        rows.push_back({"Course hash", code(*contract.courseHash)});
    }
    rows.push_back({"Contract descriptor", code(contract.descriptor)});
    for (const Item& pledge : contract.pledges) {
        rows.push_back({"Pledge " + code(pledge.name), code(pledge.mangled)});
    }
    for (const Item& remedy : contract.remedies) {
        rows.push_back({"Remedy " + code(remedy.name), code(remedy.mangled)});
    }
    out.table({"Name", "Value"}, rows);
}

}  // namespace

void renderCourse(Markdown& out, const Contract& contract) {
    renderSteps(out, contract);
    renderAmends(out, contract);
    renderHostNames(out, contract);
}

}  // namespace geas::doc
