// SF2HD portable core - lector JSON minimo (solo lectura, sin dependencias).
#pragma once
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace sf2hd { namespace json {

struct value {
	enum kind { null_k, bool_k, number_k, string_k, array_k, object_k } type = null_k;
	bool boolean = false;
	double number = 0;
	std::string text;
	std::vector<value> items;
	std::vector<std::pair<std::string, value>> members;

	const value *get(const char *key) const {
		if (type != object_k) return nullptr;
		for (auto const &m : members) if (m.first == key) return &m.second;
		return nullptr;
	}
	bool is_int() const { return type == number_k && number == double((long long)number); }
	long long as_int() const { return (long long)number; }
};

class parser {
	const char *p, *end;
	int depth = 0;
	void space() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
	bool literal(const char *word) { std::size_t n = std::strlen(word); if (std::size_t(end - p) < n || std::memcmp(p, word, n)) return false; p += n; return true; }
	bool string(std::string &out) {
		if (p >= end || *p != '"') return false;
		++p;
		while (p < end && *p != '"') {
			if (*p == '\\') {
				if (++p >= end) return false;
				switch (*p) {
					case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break;
					case 'b': out += '\b'; break; case 'f': out += '\f'; break;
					case 'u': { if (end - p < 5) return false; unsigned code = unsigned(std::strtoul(std::string(p + 1, 4).c_str(), nullptr, 16)); p += 4;
						if (code < 0x80) out += char(code); else if (code < 0x800) { out += char(0xc0 | (code >> 6)); out += char(0x80 | (code & 63)); }
						else { out += char(0xe0 | (code >> 12)); out += char(0x80 | ((code >> 6) & 63)); out += char(0x80 | (code & 63)); } break; }
					default: out += *p; break;
				}
				++p;
			} else out += *p++;
		}
		if (p >= end) return false;
		++p;
		return true;
	}
	bool parse(value &v) {
		if (++depth > 64) return false;
		space();
		if (p >= end) return false;
		bool ok = true;
		if (*p == '{') {
			v.type = value::object_k; ++p; space();
			if (p < end && *p == '}') ++p;
			else for (;;) {
				space(); std::string key;
				if (!string(key)) { ok = false; break; }
				space(); if (p >= end || *p != ':') { ok = false; break; } ++p;
				v.members.emplace_back(std::move(key), value());
				if (!parse(v.members.back().second)) { ok = false; break; }
				space(); if (p < end && *p == ',') { ++p; continue; }
				if (p < end && *p == '}') { ++p; break; }
				ok = false; break;
			}
		} else if (*p == '[') {
			v.type = value::array_k; ++p; space();
			if (p < end && *p == ']') ++p;
			else for (;;) {
				v.items.emplace_back();
				if (!parse(v.items.back())) { ok = false; break; }
				space(); if (p < end && *p == ',') { ++p; continue; }
				if (p < end && *p == ']') { ++p; break; }
				ok = false; break;
			}
		} else if (*p == '"') { v.type = value::string_k; ok = string(v.text); }
		else if (literal("true")) { v.type = value::bool_k; v.boolean = true; }
		else if (literal("false")) { v.type = value::bool_k; }
		else if (literal("null")) { v.type = value::null_k; }
		else {
			// Numero: analizador propio, independiente de la configuracion regional del proceso.
			const char *start = p; bool negative = false; double number = 0;
			if (p < end && *p == '-') { negative = true; ++p; }
			const char *digits = p;
			while (p < end && *p >= '0' && *p <= '9') number = number * 10 + (*p++ - '0');
			if (p == digits) { p = start; ok = false; }
			else {
				if (p < end && *p == '.') { ++p; double place = 0.1; while (p < end && *p >= '0' && *p <= '9') { number += (*p++ - '0') * place; place *= 0.1; } }
				if (p < end && (*p == 'e' || *p == 'E')) { ++p; bool minus = false; int exponent = 0;
					if (p < end && (*p == '+' || *p == '-')) minus = *p++ == '-';
					while (p < end && *p >= '0' && *p <= '9') exponent = exponent * 10 + (*p++ - '0');
					for (int i = 0; i < exponent && i < 400; ++i) number = minus ? number / 10 : number * 10; }
				v.type = value::number_k; v.number = negative ? -number : number;
			}
		}
		--depth;
		return ok;
	}
public:
	static bool run(const std::string &textin, value &out) {
		parser self; self.p = textin.data(); self.end = self.p + textin.size();
		if (!self.parse(out)) return false;
		self.space();
		return self.p == self.end;
	}
};

} }
