// The Markdown writer and the file level sections of geas doc, see
// docmarkdown.hpp
#include <algorithm>

#include "docmarkdown.hpp"

namespace geas::doc {

namespace {

// A table cell, a bar escaped so it never splits the row
std::string cell(std::string_view text) {
    std::string out;
    for (const char c : text) {
        out.append(c == '|' ? "\\|" : std::string(1, c));
    }
    return out;
}

std::string fieldText(const std::vector<Typed>& fields) {
    std::string out;
    for (const Typed& field : fields) {
        out.append(out.empty() ? "" : ", ").append(field.name + ": " + field.type);
    }
    return out;
}

void renderImports(Markdown& out, const File& file) {
    if (file.imports.empty()) {
        return;
    }
    std::vector<std::string> items;
    for (const Import& import : file.imports) {
        const std::string from = import.file.empty() ? "" : ", from " + code(import.file);
        items.push_back(code(import.path) + from);
    }
    out.heading(2, "Imports");
    out.bullets(items);
}

void renderRecords(Markdown& out, const File& file) {
    if (file.records.empty()) {
        return;
    }
    out.heading(2, "Records");
    for (const Record& record : file.records) {
        out.heading(3, code(record.name));
        out.paragraph(record.doc);
        std::vector<std::vector<std::string>> rows;
        for (const Typed& field : record.fields) {
            rows.push_back({code(field.name), code(field.type)});
        }
        out.table({"Field", "Type"}, rows);
        out.paragraph("Line " + std::to_string(record.line) + ".");
    }
}

void renderSums(Markdown& out, const File& file) {
    if (file.sums.empty()) {
        return;
    }
    out.heading(2, "Sums");
    for (const Sum& sum : file.sums) {
        out.heading(3, code(sum.name));
        out.paragraph(sum.doc);
        std::vector<std::vector<std::string>> rows;
        for (const Variant& variant : sum.variants) {
            const std::string payload = fieldText(variant.fields);
            rows.push_back({code(variant.name), payload.empty() ? "" : code(payload)});
        }
        out.table({"Variant", "Payload"}, rows);
        out.paragraph("Line " + std::to_string(sum.line) + ".");
    }
}

void renderAttributes(Markdown& out, const File& file) {
    if (file.attributes.empty()) {
        return;
    }
    out.heading(2, "Attributes");
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> notes;
    for (const Attribute& attribute : file.attributes) {
        rows.push_back({code(attribute.name), code(attribute.type), attribute.target,
                        attribute.isInternal ? "internal" : "", std::to_string(attribute.line)});
        if (!attribute.doc.empty()) {
            notes.push_back(code(attribute.name) + ": " + attribute.doc);
        }
    }
    out.table({"Attribute", "Type", "On", "Scope", "Line"}, rows);
    out.bullets(notes);
}

void renderProvisionals(Markdown& out, const File& file) {
    if (file.provisionals.empty()) {
        return;
    }
    out.heading(2, "Provisional clause sets");
    for (const Provisional& provisional : file.provisionals) {
        out.heading(3, code(provisional.name));
        out.paragraph(provisional.doc);
        std::vector<std::string> clauses;
        for (const std::string& clause : provisional.clauses) {
            clauses.push_back(code(clause));
        }
        out.bullets(clauses);
        const std::string scope = provisional.isInternal ? ", internal" : "";
        out.paragraph("Line " + std::to_string(provisional.line) + scope + ".");
    }
}

}  // namespace

void Markdown::heading(int level, std::string_view text) {
    out_.append(static_cast<std::size_t>(level), '#').append(" ").append(text).append("\n\n");
}

void Markdown::paragraph(std::string_view text) {
    if (!text.empty()) {
        out_.append(text).append("\n\n");
    }
}

void Markdown::bullets(const std::vector<std::string>& items) {
    for (const std::string& item : items) {
        std::string line;
        for (const char c : item) {
            line.append(c == '\n' ? "\n  " : std::string(1, c));
        }
        out_.append("- ").append(line).append("\n");
    }
    out_.append(items.empty() ? "" : "\n");
}

void Markdown::codeBlock(std::string_view text) {
    out_.append("```geas\n").append(text).append("\n```\n\n");
}

void Markdown::table(const std::vector<std::string>& header,
                     const std::vector<std::vector<std::string>>& rows) {
    if (rows.empty()) {
        return;
    }
    const auto row = [&](const std::vector<std::string>& cells) {
        out_.append("|");
        for (const std::string& text : cells) {
            out_.append(" ").append(cell(text)).append(text.empty() ? "|" : " |");
        }
        out_.append("\n");
    };
    row(header);
    row(std::vector<std::string>(header.size(), "---"));
    for (const std::vector<std::string>& cells : rows) {
        row(cells);
    }
    out_.append("\n");
}

std::string Markdown::finish() && {
    while (out_.ends_with("\n\n")) {
        out_.pop_back();
    }
    return std::move(out_);
}

std::string code(std::string_view text) {
    std::size_t longest = 0;
    std::size_t run = 0;
    for (const char c : text) {
        run = c == '`' ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    const std::string fence(longest + 1, '`');
    const bool isPadded = longest > 0;
    return fence + (isPadded ? " " : "") + std::string{text} + (isPadded ? " " : "") + fence;
}

std::string codeList(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) {
        out.append(out.empty() ? "" : ", ").append(code(item));
    }
    return out;
}

std::string renderMarkdown(const File& file) {
    Markdown out;
    const std::size_t slash = file.source.find_last_of('/');
    out.heading(1, slash == std::string::npos ? file.source : file.source.substr(slash + 1));
    out.paragraph(file.intro);
    out.paragraph("Source: " + code(file.source) + ".");
    renderImports(out, file);
    renderRecords(out, file);
    renderSums(out, file);
    renderAttributes(out, file);
    renderProvisionals(out, file);
    for (const Contract& contract : file.contracts) {
        renderContract(out, contract);
    }
    return std::move(out).finish();
}

}  // namespace geas::doc
