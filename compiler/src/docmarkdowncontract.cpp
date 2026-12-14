// The contract sections of geas doc's Markdown, see docmarkdown.hpp
#include "docmarkdown.hpp"

namespace geas::doc {

namespace {

std::string_view keywordOf(ItemKind kind) {
    switch (kind) {
        case ItemKind::Pledge: return "pledge";
        case ItemKind::Signal: return "signal";
        case ItemKind::Remedy: return "remedy";
        case ItemKind::Clause: return "clause";
    }
    return "pledge";
}

std::string paramText(const std::vector<Typed>& params) {
    std::string out;
    for (const Typed& param : params) {
        out.append(out.empty() ? "" : ", ").append(param.name + ": " + param.type);
    }
    return out;
}

std::string bodyText(const Item& item) {
    switch (item.body) {
        case BodyKind::Geas: return "Geas";
        case BodyKind::Host: return "host";
        case BodyKind::Foreign: return "foreign " + code(item.symbol);
    }
    return "Geas";
}

std::string attrText(const std::vector<AttrValue>& attrs) {
    std::string out;
    for (const AttrValue& attr : attrs) {
        out.append(out.empty() ? "" : ", ").append(code(attr.key + ": " + attr.value));
    }
    return out;
}

std::string retryText(const Retry& retry) {
    std::string out = std::to_string(retry.count);
    if (retry.everyMilliseconds) {
        out.append(", every ").append(durationText(*retry.everyMilliseconds));
    }
    if (retry.backoff) {
        out.append(", backoff ").append(*retry.backoff);
    }
    if (retry.capMilliseconds) {
        out.append(", cap ").append(durationText(*retry.capMilliseconds));
    }
    if (!retry.on.empty()) {
        out.append(", on ").append(codeList(retry.on));
    }
    return out;
}

// One callable's subsection: its line, comment, and every fact beside it
void renderItem(Markdown& out, const Item& item) {
    out.heading(4, code(item.name));
    out.codeBlock(signatureLine(item));
    out.paragraph(item.doc);
    std::vector<std::string> facts{"Line: " + std::to_string(item.line)};
    if (item.subcontract) {
        facts.push_back("Subcontract: " + code(*item.subcontract) +
                        (item.isTransactional ? ", transactional" : ""));
    }
    if (item.kind == ItemKind::Pledge || item.kind == ItemKind::Remedy) {
        facts.push_back("Body: " + bodyText(item));
    }
    for (std::string& term : termBullets(item.terms)) {
        facts.push_back(std::move(term));
    }
    if (!item.attrs.empty()) {
        facts.push_back("Attributes: " + attrText(item.attrs));
    }
    out.bullets(facts);
}

void renderItems(Markdown& out, std::string_view title, const std::vector<Item>& items) {
    if (items.empty()) {
        return;
    }
    out.heading(3, title);
    std::vector<std::vector<std::string>> rows;
    for (const Item& item : items) {
        const std::string params = paramText(item.params);
        rows.push_back({code(item.name), params.empty() ? "" : code(params),
                        item.returns.empty() ? "" : code(item.returns)});
    }
    out.table({"Name", "Parameters", "Returns"}, rows);
    for (const Item& item : items) {
        renderItem(out, item);
    }
}

void renderHeader(Markdown& out, const Contract& contract) {
    out.heading(2, "Contract " + code(contract.name));
    out.paragraph(contract.doc);
    std::vector<std::vector<std::string>> rows{
        {"Line", std::to_string(contract.line)},
        {"Version", std::to_string(contract.version)},
    };
    if (contract.termMilliseconds) {
        rows.push_back({"Term", code(durationText(*contract.termMilliseconds))});
    }
    if (contract.isInternal) {
        rows.push_back({"Scope", "internal"});
    }
    if (!contract.attrs.empty()) {
        rows.push_back({"Attributes", attrText(contract.attrs)});
    }
    if (!contract.incorporates.empty()) {
        rows.push_back({"Incorporates", codeList(contract.incorporates)});
    }
    out.table({"Fact", "Value"}, rows);
}

void renderVows(Markdown& out, const Contract& contract) {
    if (contract.vows.empty()) {
        return;
    }
    out.heading(3, "Vows");
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> notes;
    for (const Vow& vow : contract.vows) {
        rows.push_back({code(vow.name), code(vow.type),
                        vow.defaultValue ? code(*vow.defaultValue) : "required",
                        std::to_string(vow.line)});
        if (!vow.doc.empty()) {
            notes.push_back(code(vow.name) + ": " + vow.doc);
        }
    }
    out.table({"Vow", "Type", "Default", "Line"}, rows);
    out.bullets(notes);
}

void renderSubcontracts(Markdown& out, const Contract& contract) {
    if (contract.subcontracts.empty()) {
        return;
    }
    out.heading(3, "Subcontracts");
    for (std::size_t k = 0; k < contract.subcontracts.size(); ++k) {
        const Subcontract& sub = contract.subcontracts[k];
        out.heading(4, code(sub.name.value_or("subcontract " + std::to_string(k + 1))));
        out.paragraph(sub.doc);
        std::vector<std::string> facts{"Line: " + std::to_string(sub.line),
                                       "Members: " + codeList(sub.members),
                                       sub.isTransactional ? "Transactional: yes"
                                                           : "Transactional: no"};
        for (std::string& term : termBullets(sub.terms)) {
            facts.push_back(std::move(term));
        }
        if (!sub.attrs.empty()) {
            facts.push_back("Attributes: " + attrText(sub.attrs));
        }
        out.bullets(facts);
    }
}

void renderSchemas(Markdown& out, const Contract& contract) {
    if (contract.schemas.empty()) {
        return;
    }
    out.heading(3, "Schemas");
    for (const Schema& schema : contract.schemas) {
        out.heading(4, code(schema.name));
        out.paragraph(schema.doc);
        std::vector<std::vector<std::string>> rows;
        for (std::size_t i = 0; i < schema.columns.size(); ++i) {
            const Typed& column = schema.columns[i];
            rows.push_back({code(column.name), code(column.type), i == 0 ? "primary key" : ""});
        }
        out.table({"Column", "Type", "Key"}, rows);
    }
}

void renderRequirements(Markdown& out, const Requirements& requirements) {
    out.heading(3, "Requirements");
    if (!requirements.isWritten) {
        out.paragraph("No requirements block, so the defaults hold: fulfilled when every "
                      "subcontract and every loose pledge and signal is fulfilled, partial when "
                      "at least one subcontract is fulfilled, broken when every one of them is "
                      "broken.");
        std::vector<std::string> facts;
        if (!requirements.subcontracts.empty()) {
            facts.push_back("Subcontracts: " + codeList(requirements.subcontracts));
        }
        if (!requirements.items.empty()) {
            facts.push_back("Loose pledges and signals: " + codeList(requirements.items));
        }
        out.bullets(facts);
        return;
    }
    std::string lines;
    const auto add = [&](std::string_view word, const std::string& line) {
        if (!line.empty()) {
            lines.append(lines.empty() ? "" : "\n").append(word).append(": ").append(line);
        }
    };
    add("fulfill", requirements.fulfill);
    add("partial", requirements.partial);
    add("break", requirements.breakLine);
    out.codeBlock(lines);
    out.paragraph("Written at line " + std::to_string(requirements.line) + ".");
}

}  // namespace

std::string signatureLine(const Item& item) {
    std::string out{keywordOf(item.kind)};
    out.append(" ").append(item.name);
    if (item.kind == ItemKind::Remedy) {
        out.append(" for ").append(item.target);
    }
    out.append("(").append(paramText(item.params)).append(")");
    if (!item.returns.empty()) {
        out.append(" -> ").append(item.returns);
    }
    return out;
}

std::vector<std::string> termBullets(const Terms& terms) {
    std::vector<std::string> out;
    if (terms.withinMilliseconds) {
        out.push_back("Within: " + code(durationText(*terms.withinMilliseconds)));
    }
    if (!terms.after.empty()) {
        out.push_back("After: " + codeList(terms.after));
    }
    if (terms.retry) {
        out.push_back("Retry: " + retryText(*terms.retry));
    }
    return out;
}

void renderContract(Markdown& out, const Contract& contract) {
    renderHeader(out, contract);
    renderVows(out, contract);
    renderItems(out, "Pledges", contract.pledges);
    renderSubcontracts(out, contract);
    renderItems(out, "Signals", contract.signals);
    renderItems(out, "Remedies", contract.remedies);
    renderItems(out, "Clauses", contract.clauses);
    renderSchemas(out, contract);
    renderRequirements(out, contract.requirements);
    renderCourse(out, contract);
}

}  // namespace geas::doc
