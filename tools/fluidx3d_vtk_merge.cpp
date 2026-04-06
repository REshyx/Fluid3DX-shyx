// Merge FluidX3D legacy binary VTK exports (flags / rho / u) per timestep into one file.
// Binary name: mergeVtk.exe (CMake OUTPUT_NAME). Usage: mergeVtk [--dir PATH] [--initial-flags] [-f]
// Default directory is the current working directory. Output: merged-XXXXXXXXX.vtk

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <cctype>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static void strip_cr(std::string& line) {
	if (!line.empty() && line.back() == '\r')
		line.pop_back();
}

static size_t vtk_type_bytes(const std::string& t) {
	if (t == "unsigned_char" || t == "char")
		return 1u;
	if (t == "short" || t == "unsigned_short")
		return 2u;
	if (t == "int" || t == "unsigned_int" || t == "float")
		return 4u;
	if (t == "long" || t == "unsigned_long" || t == "double")
		return 8u;
	return 0u;
}

struct GridInfo {
	uint64_t nx = 0, ny = 0, nz = 0, npoints = 0;
};

struct ParsedField {
	GridInfo grid;
	std::vector<std::string> geometry_lines; // full header through POINT_DATA (FluidX3D order)
	size_t binary_offset = 0;
	size_t binary_size = 0;
	std::string vtk_type;
	int components = 0;
	std::string field_name; // from SCALARS line
};

static std::string ltrim_vtk_line(std::string s) {
	size_t i = 0u;
	while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\v' || s[i] == '\f'))
		i++;
	return s.substr(i);
}

static void ascii_upper_inplace(std::string& s) {
	for (char& c : s)
		c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
}

static bool first_token_eq_ci(const std::string& line, const char* want) {
	std::istringstream iss(ltrim_vtk_line(line));
	std::string tok;
	if (!(iss >> tok))
		return false;
	ascii_upper_inplace(tok);
	return tok == want;
}

static bool parse_dimensions(const std::string& line, GridInfo& g) {
	const std::string t = ltrim_vtk_line(line);
	std::istringstream iss(t);
	std::string tag;
	if (!(iss >> tag >> g.nx >> g.ny >> g.nz))
		return false;
	ascii_upper_inplace(tag);
	return tag == "DIMENSIONS";
}

static bool parse_point_data(const std::string& line, uint64_t& npoints) {
	const std::string t = ltrim_vtk_line(line);
	std::istringstream iss(t);
	std::string tag;
	if (!(iss >> tag >> npoints))
		return false;
	ascii_upper_inplace(tag);
	return tag == "POINT_DATA";
}

static bool parse_scalars_line(const std::string& line, std::string& name, std::string& vtk_t, int& comps) {
	const std::string t = ltrim_vtk_line(line);
	std::istringstream iss(t);
	std::string kw;
	if (!(iss >> kw >> name >> vtk_t >> comps))
		return false;
	ascii_upper_inplace(kw);
	return kw == "SCALARS";
}

// Legacy VTK header is small; read start of file and locate binary offset by bytes (avoids MSVC getline/tellg quirks).
static constexpr size_t k_vtk_header_scan_max = 1048576u; // 1 MiB

static void strip_utf8_bom(std::string& h) {
	if (h.size() >= 3u && static_cast<unsigned char>(h[0]) == 0xEFu && static_cast<unsigned char>(h[1]) == 0xBBu &&
		static_cast<unsigned char>(h[2]) == 0xBFu)
		h.erase(0, 3u);
}

static bool find_first_lookup_table_block(const std::string& h, size_t& out_binary_offset, size_t& out_header_end_before_lookup,
	std::string& err) {
	static const char* const p0 = "\nLOOKUP_TABLE default\n";
	static const char* const p1 = "\r\nLOOKUP_TABLE default\r\n";
	static const char* const p2 = "\nLOOKUP_TABLE default\r\n";
	size_t p = h.find(p0);
	if (p != std::string::npos) {
		out_header_end_before_lookup = p;
		out_binary_offset = p + std::strlen(p0);
		return true;
	}
	p = h.find(p1);
	if (p != std::string::npos) {
		out_header_end_before_lookup = p;
		out_binary_offset = p + std::strlen(p1);
		return true;
	}
	p = h.find(p2);
	if (p != std::string::npos) {
		out_header_end_before_lookup = p;
		out_binary_offset = p + std::strlen(p2);
		return true;
	}
	err = "LOOKUP_TABLE default not found in first " + std::to_string(k_vtk_header_scan_max / 1024u) +
		" KiB (truncated file, non-legacy VTK, or wrong format): ";
	return false;
}

static std::vector<std::string> split_lines_prefix(const std::string& s) {
	std::vector<std::string> lines;
	size_t i = 0u;
	while (i < s.size()) {
		size_t j = s.find('\n', i);
		std::string line = (j == std::string::npos) ? s.substr(i) : s.substr(i, j - i);
		strip_cr(line);
		line = ltrim_vtk_line(std::move(line));
		if (!line.empty())
			lines.push_back(std::move(line));
		if (j == std::string::npos)
			break;
		i = j + 1u;
	}
	return lines;
}

static bool parse_one_field_vtk(const fs::path& path, ParsedField& out, std::string& err) {
	std::ifstream f(path, std::ios::binary);
	if (!f) {
		err = "cannot open: " + path.string();
		return false;
	}
	out = ParsedField{};
	std::vector<char> buf(k_vtk_header_scan_max);
	f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
	const std::streamsize got = f.gcount();
	if (got <= 0) {
		err = "empty file: " + path.string();
		return false;
	}
	std::string h(buf.data(), buf.data() + static_cast<size_t>(got));
	strip_utf8_bom(h);
	size_t binary_offset = 0u, cut = 0u;
	if (!find_first_lookup_table_block(h, binary_offset, cut, err)) {
		err += path.string();
		if (static_cast<size_t>(got) >= k_vtk_header_scan_max)
			err += " (header may be larger than scan limit; unlikely for FluidX3D)";
		return false;
	}
	const std::string head = h.substr(0u, cut);
	if (cut < 80u) {
		err = "suspiciously short span before first LOOKUP_TABLE default (corrupt file or accidental binary match): " + path.string();
		return false;
	}
	if (head.find("vtk") == std::string::npos) {
		err = "text before first LOOKUP_TABLE default does not look like legacy VTK (missing 'vtk'): " + path.string();
		return false;
	}
	if (head.find("DIMENSIONS") == std::string::npos && head.find("dimensions") == std::string::npos) {
		err = "header before first LOOKUP_TABLE has no DIMENSIONS (wrong file or truncated header): " + path.string();
		return false;
	}
	if (head.find("POINT_DATA") == std::string::npos && head.find("point_data") == std::string::npos) {
		err = "header before first LOOKUP_TABLE has no POINT_DATA (wrong file or truncated header): " + path.string();
		return false;
	}
	const std::vector<std::string> lines = split_lines_prefix(head);
	// Scan full header; do not assume DATASET line appears before DIMENSIONS (leading spaces / odd files break that).
	for (const std::string& line : lines) {
		if (parse_dimensions(line, out.grid))
			break;
	}
	out.grid.npoints = 0ull;
	size_t point_data_index = lines.size();
	for (size_t li = 0u; li < lines.size(); ++li) {
		if (parse_point_data(lines[li], out.grid.npoints)) {
			point_data_index = li;
			break;
		}
	}
	if (point_data_index < lines.size()) {
		out.geometry_lines.clear();
		for (size_t li = 0u; li <= point_data_index; ++li)
			out.geometry_lines.push_back(lines[li]);
	}
	bool got_scalars = false;
	for (const std::string& line : lines) {
		if (!first_token_eq_ci(line, "SCALARS"))
			continue;
		if (!parse_scalars_line(line, out.field_name, out.vtk_type, out.components)) {
			err = "bad SCALARS line in " + path.string();
			return false;
		}
		got_scalars = true;
		break;
	}
	if (!got_scalars) {
		err = "no SCALARS line before first LOOKUP_TABLE in " + path.string();
		return false;
	}
	if (out.grid.nx == 0u) {
		err = "no DIMENSIONS line in header of " + path.string();
		return false;
	}
	if (out.grid.npoints == 0u) {
		err = "no POINT_DATA line in header of " + path.string();
		return false;
	}
	const uint64_t expected = out.grid.nx * out.grid.ny * out.grid.nz;
	if (expected != out.grid.npoints) {
		err = "POINT_DATA does not match DIMENSIONS in " + path.string();
		return false;
	}
	const size_t w = vtk_type_bytes(out.vtk_type);
	if (w == 0u) {
		err = "unsupported VTK type \"" + out.vtk_type + "\" in " + path.string();
		return false;
	}
	if (out.components < 1) {
		err = "invalid component count in " + path.string();
		return false;
	}
	out.binary_offset = binary_offset;
	out.binary_size = static_cast<size_t>(out.grid.npoints) * static_cast<size_t>(out.components) * w;
	const uintmax_t file_sz = fs::file_size(path);
	if (out.binary_offset + out.binary_size > static_cast<size_t>(file_sz)) {
		err = "truncated binary in " + path.string();
		return false;
	}
	return true;
}

static bool grids_match(const GridInfo& a, const GridInfo& b) {
	return a.nx == b.nx && a.ny == b.ny && a.nz == b.nz && a.npoints == b.npoints;
}

static void copy_binary_range(std::ofstream& out, const fs::path& path, size_t offset, size_t len) {
	std::ifstream in(path, std::ios::binary);
	in.seekg(static_cast<std::streamoff>(offset));
	std::vector<char> buf(1024u * 1024u);
	while (len > 0u) {
		const size_t n = std::min(buf.size(), len);
		in.read(buf.data(), static_cast<std::streamsize>(n));
		out.write(buf.data(), static_cast<std::streamsize>(n));
		len -= n;
	}
}

static void write_block(std::ofstream& out, const std::string& name, const std::string& vtk_t, int comps,
	const fs::path& path, size_t offset, size_t len) {
	out << "SCALARS " << name << " " << vtk_t << " " << comps << "\n";
	out << "LOOKUP_TABLE default\n";
	out.flush();
	copy_binary_range(out, path, offset, len);
}

static bool merge_triplet(const fs::path& dir, const std::string& ts, const fs::path& flags_path,
	const fs::path& rho_path, const fs::path& u_path, bool force, std::string& err) {
	ParsedField pf_flags, pf_rho, pf_u;
	if (!parse_one_field_vtk(flags_path, pf_flags, err))
		return false;
	if (!parse_one_field_vtk(rho_path, pf_rho, err))
		return false;
	if (!parse_one_field_vtk(u_path, pf_u, err))
		return false;
	if (!grids_match(pf_flags.grid, pf_rho.grid) || !grids_match(pf_rho.grid, pf_u.grid)) {
		err = "grid mismatch for timestep " + ts;
		return false;
	}
	if (pf_rho.field_name != "rho" || pf_u.field_name != "u") {
		err = "expected SCALARS rho and SCALARS u in rho/u files for t=" + ts;
		return false;
	}
	if (pf_flags.field_name != "flags") {
		err = "expected SCALARS flags in flags file for t=" + ts;
		return false;
	}

	const std::string out_name = "merged-" + ts + ".vtk";
	const fs::path out_path = dir / out_name;
	if (fs::exists(out_path) && !force) {
		std::cout << "skip (exists): " << out_path.string() << "\n";
		return true;
	}

	std::ofstream out(out_path, std::ios::binary);
	if (!out) {
		err = "cannot write: " + out_path.string();
		return false;
	}

	// Use rho file geometry (must match flags/u); retitle second line like FluidX3D
	std::vector<std::string> geom = pf_rho.geometry_lines;
	if (geom.size() >= 2u)
		geom[1] = "FluidX3D " + out_name;
	for (size_t i = 0u; i < geom.size(); ++i) {
		out << geom[i] << "\n";
	}

	write_block(out, "flags", pf_flags.vtk_type, pf_flags.components, flags_path, pf_flags.binary_offset,
		pf_flags.binary_size);
	write_block(out, "rho", pf_rho.vtk_type, pf_rho.components, rho_path, pf_rho.binary_offset, pf_rho.binary_size);
	write_block(out, "u", pf_u.vtk_type, pf_u.components, u_path, pf_u.binary_offset, pf_u.binary_size);

	out.close();
	std::cout << "wrote " << out_path.string() << "\n";
	return true;
}

static void print_usage() {
	std::cerr
		<< "mergeVtk - merge flags/rho/u VTK files exported by FluidX3D (press O).\n"
		<< "\n"
		<< "  --dir <path>      folder containing flags-*.vtk, rho-*.vtk, u-*.vtk (default: cwd)\n"
		<< "  --initial-flags   always merge flags-000000000.vtk with rho-T and u-T\n"
		<< "  -f, --force       overwrite existing merged-*.vtk\n"
		<< "\n"
		<< "  For each timestep, writes merged-XXXXXXXXX.vtk with flags, rho, and u.\n"
		<< "  With --initial-flags, flags always come from flags-000000000.vtk (frame 0).\n"
		<< "\n"
		<< "Example: mergeVtk.exe --dir .\\export --initial-flags -f\n";
}

int main(int argc, char** argv) {
	fs::path dir = fs::current_path();
	bool initial_flags = false;
	bool force = false;
	for (int i = 1; i < argc; ++i) {
		const std::string a = argv[i];
		if (a == "-h" || a == "--help") {
			print_usage();
			return 0;
		}
		if (a == "--initial-flags") {
			initial_flags = true;
			continue;
		}
		if (a == "-f" || a == "--force") {
			force = true;
			continue;
		}
		if (a == "--dir" && i + 1 < argc) {
			dir = fs::path(argv[++i]);
			continue;
		}
		std::cerr << "unknown argument: " << a << "\n";
		print_usage();
		return 2;
	}
	if (!fs::is_directory(dir)) {
		std::cerr << "not a directory: " << dir.string() << "\n";
		return 2;
	}

	static const std::regex re_rho(R"(^rho-(\d{9})\.vtk$)");
	std::map<std::string, bool> timestamps;
	for (const auto& ent : fs::directory_iterator(dir)) {
		if (!ent.is_regular_file())
			continue;
		const std::string fname = ent.path().filename().string();
		std::smatch m;
		if (std::regex_match(fname, m, re_rho))
			timestamps[m[1].str()] = true;
	}
	if (timestamps.empty()) {
		std::cerr << "no rho-XXXXXXXXX.vtk files in " << dir.string() << "\n";
		return 1;
	}

	const fs::path flags0 = dir / "flags-000000000.vtk";
	if (initial_flags && !fs::exists(flags0)) {
		std::cerr << "missing " << flags0.string() << " (required for --initial-flags)\n";
		return 1;
	}

	int errors = 0;
	for (const auto& kv : timestamps) {
		const std::string& ts = kv.first;
		const fs::path rho_p = dir / ("rho-" + ts + ".vtk");
		const fs::path u_p = dir / ("u-" + ts + ".vtk");
		const fs::path flags_p = initial_flags ? flags0 : (dir / ("flags-" + ts + ".vtk"));
		std::string err;
		if (!fs::exists(rho_p)) {
			std::cerr << "skip t=" << ts << ": missing " << rho_p.filename().string() << "\n";
			++errors;
			continue;
		}
		if (!fs::exists(u_p)) {
			std::cerr << "skip t=" << ts << ": missing " << u_p.filename().string() << "\n";
			++errors;
			continue;
		}
		if (!fs::exists(flags_p)) {
			std::cerr << "skip t=" << ts << ": missing " << flags_p.filename().string() << "\n";
			++errors;
			continue;
		}
		if (!merge_triplet(dir, ts, flags_p, rho_p, u_p, force, err)) {
			std::cerr << "t=" << ts << ": " << err << "\n";
			++errors;
		}
	}
	return errors > 0 ? 1 : 0;
}
