// Just enough CSV reading for our own result files.
#pragma once
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using Row = std::map<std::string, std::string>;          // column name -> text

inline std::vector<Row> read_csv(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    const auto split = [](const std::string& line) {
        std::vector<std::string> out; std::stringstream s(line); std::string cell;
        while (std::getline(s, cell, ',')) out.push_back(cell);
        return out;
    };
    std::string line;
    std::getline(in, line);
    const auto names = split(line);
    std::vector<Row> rows;
    while (std::getline(in, line)) {
        const auto cells = split(line);
        Row r;
        for (std::size_t i = 0; i < names.size() && i < cells.size(); ++i) r[names[i]] = cells[i];
        rows.push_back(r);
    }
    return rows;
}
inline double number(const Row& r, const std::string& column) { return std::stod(r.at(column)); }
