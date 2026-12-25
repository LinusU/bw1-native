// Windows registry (ADVAPI32) for the native port: an in-memory tree of keys and values, persisted
// to a text file.
//
// The game reads its install directory and settings from HKEY_CURRENT_USER and HKEY_LOCAL_MACHINE.
// The tree is loaded from BW1_REGISTRY_FILE (default ./bw1-registry.txt, relative to the game
// directory, which is the process working directory) on first use and written back on every change.
// Key and value names are case-insensitive, as on Windows; the case a name was created with is kept
// for enumeration. Values are stored byte-for-byte with their REG_* type, so REG_SZ data is kept
// exactly as the caller wrote it.
//
// File format: one record per line. Names and data are hex-encoded, so no escaping is needed, and
// an empty field is written as "-". Root is "CU" (HKEY_CURRENT_USER) or "LM" (HKEY_LOCAL_MACHINE).
//   key   <root> <hex key path>
//   value <root> <hex key path, "-" for the root> <hex value name> <REG_* type> <hex data>
//
// First run (no file yet): the tree is seeded with what an installed Black & White 1.20 has under
// Software\Lionhead Studios Ltd\Black & White, in both roots:
//   GameDir          REG_SZ    "."   the game directory (relative, so it resolves from the cwd).
//                                    PathCreator falls back to \dev\black when this is missing.
//   GameVersion      REG_DWORD 120   read by the loading screen as V1.20.
//   IsDeveloperPatch REG_DWORD 0     read by the loading screen.
// Everything else is left absent, which is what the game expects on a clean machine (the BWSetup
// and Audio\Override keys, and the LHVersion blocks, are all optional reads with defaults).
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <sys/types.h>
#include <unistd.h>

#include "frame_replay.h"
#include "immortal.h"

#ifndef ERROR_KEY_DELETED
#define ERROR_KEY_DELETED 1018L
#endif

namespace
{
// Case-insensitive ordering for names (ASCII only, which is all the game's keys use).
struct NameLess
{
	bool operator()(const std::string& a, const std::string& b) const
	{
		return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
			return tolower(static_cast<unsigned char>(x)) < tolower(static_cast<unsigned char>(y));
		});
	}
};

struct Node;

struct Value
{
	std::string name;
	DWORD type;
	std::vector<BYTE> data;
};

struct Node
{
	std::string name;
	bool deleted = false;
	std::map<std::string, std::shared_ptr<Node>, NameLess> keys;
	std::map<std::string, Value, NameLess> values;
};

// Open key handles. RegCloseKey only dereferences handles it finds in g_handles, so a stale or
// uninitialised HKEY (the decomp closes its result after a failed open) is rejected, not crashed on.
struct Handle
{
	std::shared_ptr<Node> node;
};

bw1::Immortal<std::mutex>    g_mutexStorage; // immortal, see immortal.h
std::mutex&                  g_mutex = g_mutexStorage.get();
std::set<uintptr_t>          g_handles;
std::shared_ptr<Node>        g_roots[2]; // [0] HKEY_CURRENT_USER, [1] HKEY_LOCAL_MACHINE
bool                         g_loaded = false;
std::string                  g_path;

enum
{
	ROOT_CURRENT_USER = 0,
	ROOT_LOCAL_MACHINE = 1
};

const char* const GAME_KEY = "Software\\Lionhead Studios Ltd\\Black & White";

void SeedDefaults()
{
	static const char game_dir[] = ".";
	for (int root = 0; root < 2; root++)
	{
		std::shared_ptr<Node> node = g_roots[root];
		for (const std::string& part : {std::string("Software"), std::string("Lionhead Studios Ltd"),
		                                std::string("Black & White")})
		{
			std::shared_ptr<Node>& child = node->keys[part];
			if (!child)
			{
				child = std::make_shared<Node>();
				child->name = part;
			}
			node = child;
		}
		node->values["GameDir"] = Value{"GameDir", REG_SZ, std::vector<BYTE>(game_dir, game_dir + sizeof(game_dir))};
		DWORD version = 120;
		DWORD developer_patch = 0;
		node->values["GameVersion"] = Value{"GameVersion", REG_DWORD, std::vector<BYTE>((BYTE*)&version, (BYTE*)&version + 4)};
		node->values["IsDeveloperPatch"] =
			Value{"IsDeveloperPatch", REG_DWORD, std::vector<BYTE>((BYTE*)&developer_patch, (BYTE*)&developer_patch + 4)};
	}
}

std::string ToHex(const void* data, size_t size)
{
	if (size == 0)
		return "-";
	static const char digits[] = "0123456789abcdef";
	const unsigned char* bytes = static_cast<const unsigned char*>(data);
	std::string          out;
	for (size_t i = 0; i < size; i++)
	{
		out += digits[bytes[i] >> 4];
		out += digits[bytes[i] & 15];
	}
	return out;
}

int HexDigit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

bool FromHex(const std::string& text, std::vector<BYTE>& out)
{
	out.clear();
	if (text == "-")
		return true;
	if (text.size() % 2 != 0)
		return false;
	for (size_t i = 0; i < text.size(); i += 2)
	{
		int high = HexDigit(text[i]);
		int low = HexDigit(text[i + 1]);
		if (high < 0 || low < 0)
			return false;
		out.push_back(static_cast<BYTE>(high * 16 + low));
	}
	return true;
}

std::string FromHexString(const std::string& text, bool* ok)
{
	std::vector<BYTE> bytes;
	*ok = FromHex(text, bytes);
	return std::string(bytes.begin(), bytes.end());
}

bool WriteTree(FILE* file, const char* root, const std::string& path, const Node& node)
{
	for (auto it = node.keys.begin(); it != node.keys.end(); ++it)
	{
		std::string child = path.empty() ? it->second->name : path + "\\" + it->second->name;
		fprintf(file, "key %s %s\n", root, ToHex(child.data(), child.size()).c_str());
		if (!WriteTree(file, root, child, *it->second))
			return false;
	}
	std::string path_hex = ToHex(path.data(), path.size());
	for (auto it = node.values.begin(); it != node.values.end(); ++it)
	{
		const Value& value = it->second;
		fprintf(file, "value %s %s %s %u %s\n", root, path_hex.c_str(),
		        ToHex(value.name.data(), value.name.size()).c_str(), static_cast<unsigned>(value.type),
		        ToHex(value.data.data(), value.data.size()).c_str());
	}
	return true;
}

bool Save()
{
	std::string temp = g_path + ".tmp";
	FILE*       file = fopen(temp.c_str(), "wb");
	if (file == NULL)
		return false;
	fprintf(file, "# bw1-native registry: see compat/src/advapi32_registry.cpp for the format.\n");
	bool ok = WriteTree(file, "CU", "", *g_roots[ROOT_CURRENT_USER]) &&
	          WriteTree(file, "LM", "", *g_roots[ROOT_LOCAL_MACHINE]);
	ok = (fclose(file) == 0) && ok;
	return ok && rename(temp.c_str(), g_path.c_str()) == 0;
}

// Splits a registry path on backslashes, ignoring empty components.
std::vector<std::string> SplitPath(const char* path)
{
	std::vector<std::string> parts;
	std::string              current;
	for (const char* p = path;; p++)
	{
		if (*p == '\\' || *p == '\0')
		{
			if (!current.empty())
				parts.push_back(current);
			current.clear();
			if (*p == '\0')
				break;
		}
		else
		{
			current += *p;
		}
	}
	return parts;
}

// Walks `path` from `start`, creating missing components when `create` is set. `created` reports
// whether anything was created.
std::shared_ptr<Node> Walk(std::shared_ptr<Node> node, const char* path, bool create, bool* created)
{
	if (created != NULL)
		*created = false;
	for (const std::string& part : SplitPath(path))
	{
		auto it = node->keys.find(part);
		if (it != node->keys.end())
		{
			node = it->second;
			continue;
		}
		if (!create)
			return nullptr;
		std::shared_ptr<Node> child = std::make_shared<Node>();
		child->name = part;
		node->keys[part] = child;
		node = child;
		if (created != NULL)
			*created = true;
	}
	return node;
}

void LoadLine(const std::string& line)
{
	std::istringstream in(line);
	std::string        kind;
	std::string        root;
	std::string        path_hex;
	if (!(in >> kind) || kind[0] == '#')
		return;
	if (!(in >> root >> path_hex))
	{
		fprintf(stderr, "bw1-registry: malformed line ignored: %s\n", line.c_str());
		return;
	}
	bool        ok = true;
	std::string path = FromHexString(path_hex, &ok);
	if (!ok || (root != "CU" && root != "LM"))
	{
		fprintf(stderr, "bw1-registry: malformed line ignored: %s\n", line.c_str());
		return;
	}
	std::shared_ptr<Node> base = g_roots[root == "CU" ? ROOT_CURRENT_USER : ROOT_LOCAL_MACHINE];
	if (kind == "key")
	{
		Walk(base, path.c_str(), true, NULL);
		return;
	}
	std::string name_hex;
	std::string type_text;
	std::string data_hex;
	std::vector<BYTE> data;
	if (kind != "value" || !(in >> name_hex >> type_text >> data_hex))
	{
		fprintf(stderr, "bw1-registry: malformed line ignored: %s\n", line.c_str());
		return;
	}
	std::string name = FromHexString(name_hex, &ok);
	if (!ok || !FromHex(data_hex, data))
	{
		fprintf(stderr, "bw1-registry: malformed line ignored: %s\n", line.c_str());
		return;
	}
	std::shared_ptr<Node> node = Walk(base, path.c_str(), true, NULL);
	node->values[name] = Value{name, static_cast<DWORD>(std::strtoul(type_text.c_str(), NULL, 10)), data};
}

void EnsureLoaded()
{
	if (g_loaded)
		return;
	g_loaded = true;
	for (std::shared_ptr<Node>& root : g_roots)
		root = std::make_shared<Node>();

	const char* env = getenv("BW1_REGISTRY_FILE");
	g_path = (env != NULL && *env != '\0') ? env : "./bw1-registry.txt";

	FILE* file = fopen(g_path.c_str(), "rb");
	// A frame replay imports a registry overlay, not a full native install.
	if (!file || bw1::FrameReplay::Get())
		SeedDefaults();
	if (file == NULL)
	{
		if (!Save())
			fprintf(stderr, "bw1-registry: cannot write %s; registry changes will not persist\n", g_path.c_str());
		return;
	}
	char*  line = NULL;
	size_t capacity = 0;
	ssize_t length;
	while ((length = getline(&line, &capacity, file)) != -1)
		LoadLine(std::string(line, static_cast<size_t>(length)));
	free(line);
	fclose(file);
}

bool IsPredefinedRoot(HKEY key)
{
	return key == HKEY_CLASSES_ROOT || key == HKEY_CURRENT_USER || key == HKEY_LOCAL_MACHINE || key == HKEY_USERS ||
	       key == HKEY_PERFORMANCE_DATA || key == HKEY_CURRENT_CONFIG;
}

// The tree node behind an HKEY, or null if it is not an open key.
std::shared_ptr<Node> NodeFor(HKEY key)
{
	EnsureLoaded();
	if (key == HKEY_CURRENT_USER)
		return g_roots[ROOT_CURRENT_USER];
	if (key == HKEY_LOCAL_MACHINE)
		return g_roots[ROOT_LOCAL_MACHINE];
	if (IsPredefinedRoot(key))
		BW1_UNIMPLEMENTED("registry root other than HKEY_CURRENT_USER and HKEY_LOCAL_MACHINE");
	if (g_handles.count(reinterpret_cast<uintptr_t>(key)) == 0)
		return nullptr;
	return reinterpret_cast<Handle*>(key)->node;
}

HKEY MakeHandle(const std::shared_ptr<Node>& node)
{
	Handle* handle = new Handle{node};
	g_handles.insert(reinterpret_cast<uintptr_t>(handle));
	return reinterpret_cast<HKEY>(handle);
}

// Copies a value's data out with the RegQueryValueEx/RegEnumValue buffer rules: a null buffer
// reports the size only, and a short buffer returns ERROR_MORE_DATA with the size needed.
LONG CopyData(const Value& value, LPDWORD lpType, LPBYTE lpData, LPDWORD lpcbData)
{
	if (lpType != NULL)
		*lpType = value.type;
	if (lpData == NULL)
	{
		if (lpcbData != NULL)
			*lpcbData = static_cast<DWORD>(value.data.size());
		return ERROR_SUCCESS;
	}
	if (lpcbData == NULL)
		return ERROR_INVALID_PARAMETER;
	if (*lpcbData < value.data.size())
	{
		*lpcbData = static_cast<DWORD>(value.data.size());
		return ERROR_MORE_DATA;
	}
	if (!value.data.empty())
		memcpy(lpData, value.data.data(), value.data.size());
	*lpcbData = static_cast<DWORD>(value.data.size());
	return ERROR_SUCCESS;
}

LONG OpenKey(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult)
{
	std::shared_ptr<Node> base = NodeFor(hKey);
	if (base == nullptr)
		return ERROR_INVALID_HANDLE;
	std::shared_ptr<Node> node = Walk(base, lpSubKey != NULL ? lpSubKey : "", false, NULL);
	if (node == nullptr)
		return ERROR_FILE_NOT_FOUND;
	*phkResult = MakeHandle(node);
	return ERROR_SUCCESS;
}

LONG CreateKey(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult, LPDWORD lpdwDisposition)
{
	std::shared_ptr<Node> base = NodeFor(hKey);
	if (base == nullptr)
		return ERROR_INVALID_HANDLE;
	if (base->deleted)
		return ERROR_KEY_DELETED;
	bool                  created = false;
	std::shared_ptr<Node> node = Walk(base, lpSubKey != NULL ? lpSubKey : "", true, &created);
	if (created && !Save())
		return ERROR_WRITE_FAULT;
	if (lpdwDisposition != NULL)
		*lpdwDisposition = created ? REG_CREATED_NEW_KEY : REG_OPENED_EXISTING_KEY;
	*phkResult = MakeHandle(node);
	return ERROR_SUCCESS;
}

} // namespace

BW1_EXTERN_C_BEGIN

LONG WINAPI RegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (phkResult == NULL)
		return ERROR_INVALID_PARAMETER;
	return OpenKey(hKey, lpSubKey, phkResult);
}

LONG WINAPI RegOpenKeyA(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (phkResult == NULL)
		return ERROR_INVALID_PARAMETER;
	return OpenKey(hKey, lpSubKey, phkResult);
}

LONG WINAPI RegCreateKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD Reserved, LPSTR lpClass, DWORD dwOptions,
                            REGSAM samDesired, LPSECURITY_ATTRIBUTES lpSecurityAttributes, PHKEY phkResult,
                            LPDWORD lpdwDisposition)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (phkResult == NULL)
		return ERROR_INVALID_PARAMETER;
	if (lpClass != NULL && *lpClass != '\0')
		BW1_UNIMPLEMENTED("RegCreateKeyExA with a key class");
	if ((dwOptions & REG_OPTION_VOLATILE) != 0)
		BW1_UNIMPLEMENTED("RegCreateKeyExA with REG_OPTION_VOLATILE");
	return CreateKey(hKey, lpSubKey, phkResult, lpdwDisposition);
}

LONG WINAPI RegCreateKeyA(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (phkResult == NULL)
		return ERROR_INVALID_PARAMETER;
	return CreateKey(hKey, lpSubKey, phkResult, NULL);
}

LONG WINAPI RegCloseKey(HKEY hKey)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (IsPredefinedRoot(hKey))
		return ERROR_SUCCESS;
	if (g_handles.erase(reinterpret_cast<uintptr_t>(hKey)) == 0)
		return ERROR_INVALID_HANDLE;
	delete reinterpret_cast<Handle*>(hKey);
	return ERROR_SUCCESS;
}

LONG WINAPI RegSetValueExA(HKEY hKey, LPCSTR lpValueName, DWORD Reserved, DWORD dwType, const BYTE* lpData,
                           DWORD cbData)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       node = NodeFor(hKey);
	if (node == nullptr)
		return ERROR_INVALID_HANDLE;
	if (node->deleted)
		return ERROR_KEY_DELETED;
	if (lpData == NULL && cbData != 0)
		return ERROR_INVALID_PARAMETER;
	std::string name = lpValueName != NULL ? lpValueName : "";
	Value       value{name, dwType, std::vector<BYTE>()};
	if (cbData != 0)
		value.data.assign(lpData, lpData + cbData);
	node->values[name] = value;
	return Save() ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

LONG WINAPI RegQueryValueExA(HKEY hKey, LPCSTR lpValueName, LPDWORD lpReserved, LPDWORD lpType, LPBYTE lpData,
                             LPDWORD lpcbData)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       node = NodeFor(hKey);
	if (node == nullptr)
		return ERROR_INVALID_HANDLE;
	auto it = node->values.find(lpValueName != NULL ? lpValueName : "");
	if (it == node->values.end())
		return ERROR_FILE_NOT_FOUND;
	return CopyData(it->second, lpType, lpData, lpcbData);
}

LONG WINAPI RegDeleteValueA(HKEY hKey, LPCSTR lpValueName)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       node = NodeFor(hKey);
	if (node == nullptr)
		return ERROR_INVALID_HANDLE;
	if (node->deleted)
		return ERROR_KEY_DELETED;
	if (node->values.erase(lpValueName != NULL ? lpValueName : "") == 0)
		return ERROR_FILE_NOT_FOUND;
	return Save() ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

// RegDeleteKey on NT does not delete subkeys: a key with subkeys fails with ERROR_ACCESS_DENIED.
LONG WINAPI RegDeleteKeyA(HKEY hKey, LPCSTR lpSubKey)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       base = NodeFor(hKey);
	if (base == nullptr)
		return ERROR_INVALID_HANDLE;
	std::vector<std::string> parts = SplitPath(lpSubKey != NULL ? lpSubKey : "");
	if (parts.empty())
		return ERROR_INVALID_PARAMETER;
	std::string leaf = parts.back();
	parts.pop_back();
	std::string parent_path;
	for (const std::string& part : parts)
		parent_path += (parent_path.empty() ? "" : "\\") + part;
	std::shared_ptr<Node> parent = Walk(base, parent_path.c_str(), false, NULL);
	if (parent == nullptr)
		return ERROR_FILE_NOT_FOUND;
	auto it = parent->keys.find(leaf);
	if (it == parent->keys.end())
		return ERROR_FILE_NOT_FOUND;
	if (!it->second->keys.empty())
		return ERROR_ACCESS_DENIED;
	it->second->deleted = true;
	parent->keys.erase(it);
	return Save() ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

LONG WINAPI RegEnumKeyA(HKEY hKey, DWORD dwIndex, LPSTR lpName, DWORD cchName)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       node = NodeFor(hKey);
	if (node == nullptr)
		return ERROR_INVALID_HANDLE;
	if (dwIndex >= node->keys.size())
		return ERROR_NO_MORE_ITEMS;
	auto it = std::next(node->keys.begin(), dwIndex);
	if (it->second->name.size() >= cchName)
		return ERROR_MORE_DATA;
	strcpy(lpName, it->second->name.c_str());
	return ERROR_SUCCESS;
}

LONG WINAPI RegEnumValueA(HKEY hKey, DWORD dwIndex, LPSTR lpValueName, LPDWORD lpcchValueName, LPDWORD lpReserved,
                          LPDWORD lpType, LPBYTE lpData, LPDWORD lpcbData)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       node = NodeFor(hKey);
	if (node == nullptr)
		return ERROR_INVALID_HANDLE;
	if (lpcchValueName == NULL)
		return ERROR_INVALID_PARAMETER;
	if (dwIndex >= node->values.size())
		return ERROR_NO_MORE_ITEMS;
	const Value& value = std::next(node->values.begin(), dwIndex)->second;
	if (value.name.size() >= *lpcchValueName)
	{
		*lpcchValueName = static_cast<DWORD>(value.name.size());
		return ERROR_MORE_DATA;
	}
	strcpy(lpValueName, value.name.c_str());
	LONG result = CopyData(value, lpType, lpData, lpcbData);
	// A short data buffer leaves the name size alone, so callers can retry with the same name buffer size.
	if (result != ERROR_MORE_DATA)
		*lpcchValueName = static_cast<DWORD>(value.name.size());
	return result;
}

LONG WINAPI RegQueryInfoKeyA(HKEY hKey, LPSTR lpClass, LPDWORD lpcchClass, LPDWORD lpReserved, LPDWORD lpcSubKeys,
                             LPDWORD lpcbMaxSubKeyLen, LPDWORD lpcbMaxClassLen, LPDWORD lpcValues,
                             LPDWORD lpcbMaxValueNameLen, LPDWORD lpcbMaxValueLen, LPDWORD lpcbSecurityDescriptor,
                             void* lpftLastWriteTime)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::shared_ptr<Node>       node = NodeFor(hKey);
	if (node == nullptr)
		return ERROR_INVALID_HANDLE;
	if (lpftLastWriteTime != NULL)
		BW1_UNIMPLEMENTED("RegQueryInfoKeyA with lpftLastWriteTime");
	if (lpClass != NULL)
	{
		if (lpcchClass == NULL)
			return ERROR_INVALID_PARAMETER;
		lpClass[0] = '\0';
		*lpcchClass = 0; // Keys have no class names in this implementation.
	}
	DWORD max_key = 0;
	for (auto it = node->keys.begin(); it != node->keys.end(); ++it)
		max_key = std::max<DWORD>(max_key, static_cast<DWORD>(it->second->name.size()));
	DWORD max_value_name = 0;
	DWORD max_value = 0;
	for (auto it = node->values.begin(); it != node->values.end(); ++it)
	{
		max_value_name = std::max<DWORD>(max_value_name, static_cast<DWORD>(it->second.name.size()));
		max_value = std::max<DWORD>(max_value, static_cast<DWORD>(it->second.data.size()));
	}
	if (lpcSubKeys != NULL)
		*lpcSubKeys = static_cast<DWORD>(node->keys.size());
	if (lpcbMaxSubKeyLen != NULL)
		*lpcbMaxSubKeyLen = max_key;
	if (lpcbMaxClassLen != NULL)
		*lpcbMaxClassLen = 0;
	if (lpcValues != NULL)
		*lpcValues = static_cast<DWORD>(node->values.size());
	if (lpcbMaxValueNameLen != NULL)
		*lpcbMaxValueNameLen = max_value_name;
	if (lpcbMaxValueLen != NULL)
		*lpcbMaxValueLen = max_value;
	if (lpcbSecurityDescriptor != NULL)
		*lpcbSecurityDescriptor = 0;
	return ERROR_SUCCESS;
}

BW1_EXTERN_C_END
