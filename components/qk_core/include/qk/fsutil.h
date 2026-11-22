// Operazioni sui file con le sole funzioni POSIX: lo stesso codice gira sulla Capsule (microSD in
// FAT tramite il VFS di ESP-IDF) e sul PC per le prove.
#pragma once

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace qk::fs {

bool exists(const std::string& path);
bool make_dir(const std::string& path);  // riesce anche se esiste già
bool remove_file(const std::string& path);
// Sostituisce la destinazione se esiste (su FAT rename da solo fallirebbe).
bool rename_file(const std::string& from, const std::string& to);
long file_size(const std::string& path);  // -1 se manca

bool read_text(const std::string& path, std::string& out, size_t max_bytes = 8192);
bool write_text(const std::string& path, std::string_view text);

// Nomi (senza percorso) dei file della cartella.
std::vector<std::string> list_dir(const std::string& dir);

// Forza la scrittura fisica: dopo, un'interruzione di corrente non perde i dati già scritti.
bool sync_file(std::FILE* file);

std::string join(const std::string& dir, const std::string& name);

}  // namespace qk::fs
