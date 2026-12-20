// geas doc's JSON form, see doc.hpp. Every object of one kind carries the
// same keys in the same order, an absent value written null, and a duration
// is a count of milliseconds
#include "doc.hpp"
#include "json.hpp"

namespace geas::doc {

namespace {

using json::Value;

constexpr int formatVersion = 1;

Value text(std::string_view value) {
    return json::makeString(value);
}

Value number(std::int64_t value) {
    return json::makeNumber(static_cast<double>(value));
}

Value optionalNumber(const std::optional<std::int64_t>& value) {
    return value ? number(*value) : json::makeNull();
}

Value optionalText(const std::optional<std::string>& value) {
    return value ? text(*value) : json::makeNull();
}

Value texts(const std::vector<std::string>& values) {
    std::vector<Value> items;
    for (const std::string& value : values) {
        items.push_back(text(value));
    }
    return json::makeArray(std::move(items));
}

Value typedList(const std::vector<Typed>& values, std::string_view key) {
    std::vector<Value> items;
    for (const Typed& value : values) {
        items.push_back(json::makeObject({{key, text(value.name)}, {"type", text(value.type)}}));
    }
    return json::makeArray(std::move(items));
}

Value attrList(const std::vector<AttrValue>& attrs) {
    std::vector<Value> items;
    for (const AttrValue& attr : attrs) {
        items.push_back(json::makeObject({{"key", text(attr.key)}, {"value", text(attr.value)}}));
    }
    return json::makeArray(std::move(items));
}

Value termsValue(const Terms& terms) {
    Value retry = json::makeNull();
    if (terms.retry) {
        retry = json::makeObject({
            {"count", number(terms.retry->count)},
            {"everyMs", optionalNumber(terms.retry->everyMilliseconds)},
            {"backoff", optionalText(terms.retry->backoff)},
            {"capMs", optionalNumber(terms.retry->capMilliseconds)},
            {"on", texts(terms.retry->on)},
        });
    }
    return json::makeObject({
        {"withinMs", optionalNumber(terms.withinMilliseconds)},
        {"after", texts(terms.after)},
        {"retry", std::move(retry)},
    });
}

std::string_view bodyWord(BodyKind body) {
    switch (body) {
        case BodyKind::Geas: return "geas";
        case BodyKind::Host: return "host";
        case BodyKind::Foreign: return "foreign";
    }
    return "geas";
}

Value itemValue(const Item& item) {
    Value out = json::makeObject({
        {"name", text(item.name)},
        {"line", number(item.line)},
        {"doc", text(item.doc)},
        {"params", typedList(item.params, "name")},
    });
    if (item.kind != ItemKind::Signal) {
        out.set("returns", text(item.returns));
    }
    if (item.kind == ItemKind::Remedy) {
        out.set("for", text(item.target));
    }
    if (item.kind == ItemKind::Clause) {
        return out;
    }
    out.set("terms", termsValue(item.terms)).set("attributes", attrList(item.attrs));
    if (item.kind != ItemKind::Remedy) {
        out.set("subcontract", optionalText(item.subcontract));
    }
    if (item.kind == ItemKind::Pledge) {
        out.set("transactional", json::makeBool(item.isTransactional));
    }
    if (item.kind == ItemKind::Pledge || item.kind == ItemKind::Remedy) {
        out.set("body", text(bodyWord(item.body)));
        out.set("symbol", item.body == BodyKind::Foreign ? text(item.symbol) : json::makeNull());
        out.set("mangled", text(item.mangled));
    }
    return out;
}

Value itemList(const std::vector<Item>& items) {
    std::vector<Value> values;
    for (const Item& item : items) {
        values.push_back(itemValue(item));
    }
    return json::makeArray(std::move(values));
}

Value vowList(const std::vector<Vow>& vows) {
    std::vector<Value> values;
    for (const Vow& vow : vows) {
        values.push_back(json::makeObject({
            {"name", text(vow.name)},
            {"line", number(vow.line)},
            {"doc", text(vow.doc)},
            {"type", text(vow.type)},
            {"default", optionalText(vow.defaultValue)},
        }));
    }
    return json::makeArray(std::move(values));
}

Value subList(const std::vector<Subcontract>& subs) {
    std::vector<Value> values;
    for (const Subcontract& sub : subs) {
        values.push_back(json::makeObject({
            {"name", optionalText(sub.name)},
            {"line", number(sub.line)},
            {"doc", text(sub.doc)},
            {"transactional", json::makeBool(sub.isTransactional)},
            {"terms", termsValue(sub.terms)},
            {"attributes", attrList(sub.attrs)},
            {"members", texts(sub.members)},
        }));
    }
    return json::makeArray(std::move(values));
}

Value schemaList(const std::vector<Schema>& schemas) {
    std::vector<Value> values;
    for (const Schema& schema : schemas) {
        values.push_back(json::makeObject({
            {"name", text(schema.name)},
            {"line", number(schema.line)},
            {"doc", text(schema.doc)},
            {"columns", typedList(schema.columns, "name")},
        }));
    }
    return json::makeArray(std::move(values));
}

Value requirementsValue(const Requirements& requirements) {
    const auto line = [](const std::string& value) {
        return value.empty() ? json::makeNull() : text(value);
    };
    return json::makeObject({
        {"written", json::makeBool(requirements.isWritten)},
        {"line", requirements.isWritten ? number(requirements.line) : json::makeNull()},
        {"fulfill", line(requirements.fulfill)},
        {"partial", line(requirements.partial)},
        {"break", line(requirements.breakLine)},
        {"defaultSubcontracts", texts(requirements.subcontracts)},
        {"defaultItems", texts(requirements.items)},
    });
}

Value courseValue(const std::optional<Course>& course) {
    if (!course) {
        return json::makeNull();
    }
    std::vector<Value> steps;
    for (const Step& step : course->steps) {
        Value entry = json::makeObject({
            {"step", number(step.number)},
            {"kind", text(step.kind)},
            {"text", text(step.text)},
            {"line", number(step.line)},
            {"withinMs", optionalNumber(step.withinMilliseconds)},
            {"arms", texts(step.arms)},
            {"calls", texts(step.calls)},
        });
        // Only a course with a fork names each step's lane
        if (course->hasFork) {
            entry.set("lane", step.lane ? number(*step.lane) : json::makeNull());
        }
        steps.push_back(std::move(entry));
    }
    return json::makeObject({{"line", number(course->line)},
                             {"doc", text(course->doc)},
                             {"steps", json::makeArray(std::move(steps))}});
}

Value amendsList(const std::vector<Amends>& amends) {
    std::vector<Value> values;
    for (const Amends& block : amends) {
        values.push_back(json::makeObject({
            {"version", number(block.version)},
            {"line", number(block.line)},
            {"items", texts(block.items)},
        }));
    }
    return json::makeArray(std::move(values));
}

Value hostValue(const Contract& contract) {
    if (contract.isInternal) {
        return json::makeNull();
    }
    return json::makeObject({
        {"shapeHash", text(contract.shapeHash)},
        {"courseHash", optionalText(contract.courseHash)},
        {"descriptor", text(contract.descriptor)},
    });
}

Value contractValue(const Contract& contract) {
    return json::makeObject({
        {"name", text(contract.name)},
        {"line", number(contract.line)},
        {"doc", text(contract.doc)},
        {"internal", json::makeBool(contract.isInternal)},
        {"version", number(contract.version)},
        {"termMs", optionalNumber(contract.termMilliseconds)},
        {"attributes", attrList(contract.attrs)},
        {"incorporates", texts(contract.incorporates)},
        {"vows", vowList(contract.vows)},
        {"pledges", itemList(contract.pledges)},
        {"subcontracts", subList(contract.subcontracts)},
        {"signals", itemList(contract.signals)},
        {"remedies", itemList(contract.remedies)},
        {"clauses", itemList(contract.clauses)},
        {"schemas", schemaList(contract.schemas)},
        {"requirements", requirementsValue(contract.requirements)},
        {"course", courseValue(contract.course)},
        {"amends", amendsList(contract.amends)},
        {"host", hostValue(contract)},
    });
}

Value recordList(const std::vector<Record>& records) {
    std::vector<Value> values;
    for (const Record& record : records) {
        values.push_back(json::makeObject({{"name", text(record.name)},
                                           {"line", number(record.line)},
                                           {"doc", text(record.doc)},
                                           {"fields", typedList(record.fields, "name")}}));
    }
    return json::makeArray(std::move(values));
}

Value sumList(const std::vector<Sum>& sums) {
    std::vector<Value> values;
    for (const Sum& sum : sums) {
        std::vector<Value> variants;
        for (const Variant& variant : sum.variants) {
            variants.push_back(json::makeObject({{"name", text(variant.name)},
                                                 {"fields", typedList(variant.fields, "name")}}));
        }
        values.push_back(json::makeObject({{"name", text(sum.name)},
                                           {"line", number(sum.line)},
                                           {"doc", text(sum.doc)},
                                           {"variants", json::makeArray(std::move(variants))}}));
    }
    return json::makeArray(std::move(values));
}

Value attributeList(const std::vector<Attribute>& attributes) {
    std::vector<Value> values;
    for (const Attribute& attribute : attributes) {
        values.push_back(json::makeObject({
            {"name", text(attribute.name)},
            {"line", number(attribute.line)},
            {"doc", text(attribute.doc)},
            {"type", text(attribute.type)},
            {"on", text(attribute.target)},
            {"internal", json::makeBool(attribute.isInternal)},
        }));
    }
    return json::makeArray(std::move(values));
}

Value provisionalList(const std::vector<Provisional>& provisionals) {
    std::vector<Value> values;
    for (const Provisional& provisional : provisionals) {
        values.push_back(json::makeObject({
            {"name", text(provisional.name)},
            {"line", number(provisional.line)},
            {"doc", text(provisional.doc)},
            {"internal", json::makeBool(provisional.isInternal)},
            {"clauses", texts(provisional.clauses)},
        }));
    }
    return json::makeArray(std::move(values));
}

Value topLevel(const File& file) {
    std::vector<Value> imports;
    for (const Import& import : file.imports) {
        imports.push_back(json::makeObject({{"path", text(import.path)},
                                            {"file", text(import.file)}}));
    }
    std::vector<Value> contracts;
    for (const Contract& contract : file.contracts) {
        contracts.push_back(contractValue(contract));
    }
    return json::makeObject({
        {"format", number(formatVersion)},
        {"source", text(file.source)},
        {"intro", text(file.intro)},
        {"imports", json::makeArray(std::move(imports))},
        {"records", recordList(file.records)},
        {"sums", sumList(file.sums)},
        {"attributes", attributeList(file.attributes)},
        {"provisionals", provisionalList(file.provisionals)},
        {"contracts", json::makeArray(std::move(contracts))},
    });
}

}  // namespace

std::string renderJSON(const File& file) {
    return json::writeIndented(topLevel(file)) + "\n";
}

}  // namespace geas::doc
