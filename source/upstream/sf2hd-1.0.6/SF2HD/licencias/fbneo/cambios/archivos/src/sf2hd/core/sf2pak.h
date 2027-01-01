// sf2pak.h - lector de referencia del formato SF2HDPAK v1 (CARGA-B, 20-oct-2026). Solo cabecera, C++11, portable
// (sin API de Windows: std::FILE). Pensado para el nucleo HD: sin estado global, sin hilos propios, sin escribir nada.
// Especificacion completa: ESPECIFICACION-SF2HDPAK.txt. Resumen (todo little-endian):
//   Cabecera 64 B: "SF2HDPAK" | u16 version=1 | u16 header_size=64 | u32 flags | u32 count | u32 index_off | u32 index_size
//                  | u32 names_off | u32 names_size | u64 data_off | u64 file_size | u32 index_crc32 | u32 reservado[3]
//   Indice: count x 48 B { u32 name_off, u16 name_len, u16 codec(0 crudo,1 LZ4 bloque,2 QOI), u16 w, u16 h, u32 tflags
//                          (bit0 invisibles a 0, bit1 DELTA sobre base), u32 base_name_off, u16 base_name_len, u16 0,
//                          u64 data_off (desde data_off de cabecera), u32 stored, u32 raw (=w*h*4), u32 crc32(raw final), u32 0 }
//   Nombres: rutas utf-8 'sf2hd/<paquete>/<archivo>.png' (las mismas claves que usa el nucleo), sin terminador.
//   Datos: pixeles BGRA = uint32 ARGB little-endian (la representacion de texture::argb), cada bloque alineado a 64 B.
//   DELTA: los bytes descomprimidos se SUMAN (mod 256, byte a byte) a la textura base ya decodificada (color alterno).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace sf2pak {

inline std::uint32_t crc32(const unsigned char *p, std::size_t n) {
	static std::uint32_t t[256]; static bool init = false;
	if (!init) { for (std::uint32_t i = 0; i < 256; i++) { std::uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; } init = true; }
	std::uint32_t c = 0xffffffffu; while (n--) c = t[(c ^ *p++) & 255] ^ (c >> 8); return c ^ 0xffffffffu;
}

// Decodificador de bloque LZ4 con limites comprobados (no lee ni escribe fuera de los buferes).
inline bool lz4_decode(const unsigned char *src, std::size_t sn, unsigned char *dst, std::size_t dn) {
	const unsigned char *ip = src, *iend = src + sn; unsigned char *op = dst, *oend = dst + dn;
	while (ip < iend) {
		unsigned tok = *ip++; std::size_t lit = tok >> 4;
		if (lit == 15) { unsigned s; do { if (ip >= iend) return false; s = *ip++; lit += s; } while (s == 255); }
		if (std::size_t(iend - ip) < lit || std::size_t(oend - op) < lit) return false;
		std::memcpy(op, ip, lit); op += lit; ip += lit;
		if (ip >= iend) break;
		if (iend - ip < 2) return false;
		std::size_t off = ip[0] | (std::size_t(ip[1]) << 8); ip += 2;
		if (!off || off > std::size_t(op - dst)) return false;
		std::size_t ml = tok & 15;
		if (ml == 15) { unsigned s; do { if (ip >= iend) return false; s = *ip++; ml += s; } while (s == 255); }
		ml += 4; if (std::size_t(oend - op) < ml) return false;
		const unsigned char *m = op - off;
		if (off >= 8) { while (ml >= 8) { std::memcpy(op, m, 8); op += 8; m += 8; ml -= 8; } }
		while (ml--) *op++ = *m++;
	}
	return op == oend;
}

// Decodificador QOI (qoiformat.org, especificacion 1.0) con limites comprobados. Escribe uint32 ARGB (bytes B,G,R,A).
inline bool qoi_decode(const unsigned char *d, std::size_t n, std::uint32_t *out, std::uint32_t w, std::uint32_t h) {
	if (n < 22 || std::memcmp(d, "qoif", 4)) return false;
	std::uint32_t qw = (std::uint32_t(d[4]) << 24) | (d[5] << 16) | (d[6] << 8) | d[7], qh = (std::uint32_t(d[8]) << 24) | (d[9] << 16) | (d[10] << 8) | d[11];
	if (qw != w || qh != h) return false;
	std::uint32_t idx[64] = {0}; unsigned r = 0, g = 0, b = 0, a = 255; std::size_t p = 14, end = n - 8; unsigned run = 0;
	const std::size_t px = std::size_t(w) * h;
	for (std::size_t i = 0; i < px; i++) {
		if (run) run--;
		else {
			if (p >= end) return false;
			unsigned b1 = d[p++];
			if (b1 == 0xfe) { if (end - p < 3) return false; r = d[p]; g = d[p + 1]; b = d[p + 2]; p += 3; }
			else if (b1 == 0xff) { if (end - p < 4) return false; r = d[p]; g = d[p + 1]; b = d[p + 2]; a = d[p + 3]; p += 4; }
			else switch (b1 >> 6) {
				case 0: { std::uint32_t c = idx[b1]; a = c >> 24; r = (c >> 16) & 255; g = (c >> 8) & 255; b = c & 255; break; }
				case 1: r = (r + ((b1 >> 4) & 3) - 2) & 255; g = (g + ((b1 >> 2) & 3) - 2) & 255; b = (b + (b1 & 3) - 2) & 255; break;
				case 2: { if (p >= end) return false; unsigned b2 = d[p++]; int vg = int(b1 & 0x3f) - 32;
					r = unsigned(int(r) + vg - 8 + int((b2 >> 4) & 15)) & 255; g = unsigned(int(g) + vg) & 255; b = unsigned(int(b) + vg - 8 + int(b2 & 15)) & 255; break; }
				default: run = b1 & 0x3f; break;
			}
			idx[(r * 3 + g * 5 + b * 7 + a * 11) & 63] = (a << 24) | (r << 16) | (g << 8) | b;
		}
		out[i] = (a << 24) | (r << 16) | (g << 8) | b;
	}
	return true;
}

struct entry { std::string name, base; std::uint32_t codec = 0, w = 0, h = 0, flags = 0, stored = 0, raw = 0, crc = 0; std::uint64_t off = 0; };

class archive {
public:
	// Lee el archivo entero con UNA lectura secuencial (lo que importa en disco duro). Valida cabecera e indice.
	bool open(const char *path, std::string *error = nullptr) {
		std::FILE *f = std::fopen(path, "rb"); if (!f) return fail(error, "no se pudo abrir");
		std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
		if (n < 64 || n > 1024L * 1024 * 1024) { std::fclose(f); return fail(error, "tamano invalido"); }
		bytes_.resize(std::size_t(n));
		std::size_t got = std::fread(bytes_.data(), 1, bytes_.size(), f); std::fclose(f);
		if (got != bytes_.size()) return fail(error, "lectura corta");
		return parse(error, bytes_.size());
	}
	// Alternativa: el anfitrion ya tiene los bytes (p. ej. leidos con su propia E/S o mapeados).
	bool adopt(std::vector<unsigned char> &&data, std::string *error = nullptr) { bytes_ = std::move(data); return parse(error, bytes_.size()); }
	// v25v: SOLO EL INDICE (para leer unas pocas texturas sueltas sin traer el pak entero). head_size: cuantos bytes del principio hacen
	// falta (0 = cabecera invalida) y tamano total del archivo segun su cabecera; adopt_index recibe justo esos bytes.
	static std::size_t head_size(const std::vector<unsigned char> &h, std::uint64_t &file_size) {
		if (h.size() < 64 || std::memcmp(h.data(), "SF2HDPAK", 8)) return 0;
		std::uint32_t io, is, no, ns; std::memcpy(&io, &h[20], 4); std::memcpy(&is, &h[24], 4); std::memcpy(&no, &h[28], 4); std::memcpy(&ns, &h[32], 4); std::memcpy(&file_size, &h[44], 8);
		std::uint64_t a = std::uint64_t(io) + is, b = std::uint64_t(no) + ns, n = a > b ? a : b;
		return n < 64 || n > file_size || n > 64u * 1024 * 1024 ? 0 : std::size_t(n);
	}
	bool adopt_index(std::vector<unsigned char> &&head, std::uint64_t file_size, std::string *error = nullptr) { bytes_ = std::move(head); bool ok = parse(error, file_size); release(); return ok; }
	std::uint64_t file_offset(std::size_t i) const { return data_off_ + entries_[i].off; }      // donde empieza el bloque comprimido de la textura i

	std::size_t count() const { return entries_.size(); }
	const entry &at(std::size_t i) const { return entries_[i]; }
	int find(const std::string &name) const {      // busqueda binaria: el indice va ordenado por nombre
		std::size_t lo = 0, hi = entries_.size();
		while (lo < hi) { std::size_t mid = (lo + hi) / 2; int c = entries_[mid].name.compare(name); if (!c) return int(mid); if (c < 0) lo = mid + 1; else hi = mid; }
		return -1;
	}
	// Decodifica la textura i en argb (w*h uint32 ARGB). base: textura base ya decodificada si la entrada es DELTA.
	bool decode(std::size_t i, std::vector<std::uint32_t> &argb, const std::vector<std::uint32_t> *base = nullptr, bool check_crc = true) const {
		if (i >= entries_.size()) return false;
		const entry &e = entries_[i];
		if (data_off_ + e.off + e.stored > bytes_.size()) return false;
		return decode_block(i, bytes_.data() + data_off_ + e.off, argb, base, check_crc);
	}
	// v25v: lo mismo con el bloque comprimido (stored bytes) ya leido aparte.
	bool decode_block(std::size_t i, const unsigned char *src, std::vector<std::uint32_t> &argb, const std::vector<std::uint32_t> *base = nullptr, bool check_crc = true) const {
		if (i >= entries_.size()) return false;
		const entry &e = entries_[i];
		argb.resize(std::size_t(e.w) * e.h);
		unsigned char *dst = reinterpret_cast<unsigned char *>(argb.data());
		if (e.codec == 0) { if (e.stored != e.raw) return false; std::memcpy(dst, src, e.raw); }
		else if (e.codec == 1) { if (!lz4_decode(src, e.stored, dst, e.raw)) return false; }
		else if (e.codec == 2) { if (!qoi_decode(src, e.stored, argb.data(), e.w, e.h)) return false; }
		else return false;
		if (e.flags & 2) {      // DELTA: alterno = base + diferencia (mod 256 por byte)
			if (!base || base->size() != argb.size()) return false;
			const unsigned char *b = reinterpret_cast<const unsigned char *>(base->data());
			for (std::size_t k = 0; k < e.raw; k++) dst[k] = (unsigned char)(dst[k] + b[k]);
		}
		return !check_crc || crc32(dst, e.raw) == e.crc;
	}
	const unsigned char *block(std::size_t i) const { return bytes_.data() + data_off_ + entries_[i].off; }      // v25v FASE 1: bloque comprimido (stored bytes); solo con el archivo entero
	void release() { std::vector<unsigned char>().swap(bytes_); }      // tras decodificar todo, suelta los bytes comprimidos

private:
	std::vector<unsigned char> bytes_; std::vector<entry> entries_; std::uint64_t data_off_ = 0;
	static bool fail(std::string *e, const char *m) { if (e) *e = m; return false; }
	template <class T> T rd(std::size_t at) const { T v; std::memcpy(&v, bytes_.data() + at, sizeof v); return v; }
	bool parse(std::string *error, std::uint64_t total) {      // total: tamano del archivo (bytes_ puede traer solo el principio, hasta el fin del indice y los nombres)
		entries_.clear();
		if (bytes_.size() < 64 || std::memcmp(bytes_.data(), "SF2HDPAK", 8)) return fail(error, "no es SF2HDPAK");
		if (rd<std::uint16_t>(8) != 1 || rd<std::uint16_t>(10) != 64) return fail(error, "version no soportada");
		std::uint32_t count = rd<std::uint32_t>(16), io = rd<std::uint32_t>(20), is = rd<std::uint32_t>(24), no = rd<std::uint32_t>(28), ns = rd<std::uint32_t>(32);
		data_off_ = rd<std::uint64_t>(36); std::uint64_t fs = rd<std::uint64_t>(44);
		if (fs != total || std::uint64_t(io) + is > bytes_.size() || std::uint64_t(no) + ns > bytes_.size() || count > 100000 || is != count * 48u || std::uint64_t(io) + is > fs || std::uint64_t(no) + ns > fs || data_off_ > fs) return fail(error, "cabecera incoherente");
		if (crc32(bytes_.data() + io, is) != rd<std::uint32_t>(52)) return fail(error, "indice corrupto");
		entries_.resize(count);
		for (std::uint32_t i = 0; i < count; i++) {
			std::size_t a = io + std::size_t(i) * 48; entry &e = entries_[i];
			std::uint32_t nofs = rd<std::uint32_t>(a), bofs = rd<std::uint32_t>(a + 16); std::uint16_t nl = rd<std::uint16_t>(a + 4), bl = rd<std::uint16_t>(a + 20);
			e.codec = rd<std::uint16_t>(a + 6); e.w = rd<std::uint16_t>(a + 8); e.h = rd<std::uint16_t>(a + 10); e.flags = rd<std::uint32_t>(a + 12);
			e.off = rd<std::uint64_t>(a + 24); e.stored = rd<std::uint32_t>(a + 32); e.raw = rd<std::uint32_t>(a + 36); e.crc = rd<std::uint32_t>(a + 40);
			if (std::uint64_t(nofs) + nl > ns || std::uint64_t(bofs) + bl > ns) return fail(error, "nombre fuera de rango");
			e.name.assign(reinterpret_cast<const char *>(bytes_.data() + no + nofs), nl);
			if (bl) e.base.assign(reinterpret_cast<const char *>(bytes_.data() + no + bofs), bl);
			if (!e.w || !e.h || e.w > 8192 || e.h > 4096 || e.raw != e.w * e.h * 4u || data_off_ + e.off + e.stored > fs) return fail(error, "entrada invalida");
			if (i && entries_[i - 1].name.compare(e.name) >= 0) return fail(error, "indice sin ordenar");
		}
		return true;
	}
};

} // namespace sf2pak
