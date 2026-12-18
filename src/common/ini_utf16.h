#pragma once
// Los .ini de configuración se leen y se escriben con GetPrivateProfileStringW y WritePrivateProfileStringW. Esas
// funciones guardan el texto en la página de códigos de Windows, y una letra que no existe en ella queda como "?"
// (un nombre en cirílico o en japonés en un Windows en español, un emoji en cualquiera). Solo si el archivo ya
// empieza con la marca de UTF-16 (los bytes FF FE) lo guardan en UTF-16, donde entran todas. Las versiones
// anteriores del programa leen bien un .ini en UTF-16: usan las mismas funciones.
#include <windows.h>

#include <string>
#include <vector>

// Para llamar justo antes de guardar (no al leer: que el archivo exista o no decide el modo en el que abre el
// programa). Deja el .ini en UTF-16 con su marca: si no existe lo crea solo con la marca, y si existe sin ella lo
// convierte. Siempre se escribe en un archivo temporal y después se renombra, así un fallo a mitad de camino no
// pierde lo guardado. Si algo falla no se toca nada y se sigue guardando como antes.
inline void ini_make_utf16(const std::wstring& path) {
    std::vector<char> old;  // lo que tiene ahora, en la página de códigos de Windows
    bool existed = false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        existed = true;
        LARGE_INTEGER size{};
        // Un .ini de estos pesa menos de 1 KB: uno enorme no es nuestro y no se toca.
        bool ok = GetFileSizeEx(file, &size) && size.QuadPart <= 1024 * 1024;
        if (ok && size.QuadPart > 0) {
            old.resize(size_t(size.QuadPart));
            DWORD read = 0;
            ok = ReadFile(file, old.data(), DWORD(old.size()), &read, nullptr) && read == old.size();
        }
        CloseHandle(file);
        if (!ok) return;
        // Ya está en UTF-16 (FF FE; con FE FF, que nadie escribe aquí, tampoco se toca).
        if (old.size() >= 2 && ((old[0] == '\xFF' && old[1] == '\xFE') || (old[0] == '\xFE' && old[1] == '\xFF')))
            return;
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        return;  // existe pero no se puede leer ahora: no se toca
    }

    std::wstring text;
    if (!old.empty()) {
        int length = MultiByteToWideChar(CP_ACP, 0, old.data(), int(old.size()), nullptr, 0);
        if (length <= 0) return;
        text.resize(size_t(length));
        if (MultiByteToWideChar(CP_ACP, 0, old.data(), int(old.size()), text.data(), length) != length) return;
    }

    std::wstring temp = path + L".tmp";
    HANDLE out = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    const wchar_t mark = 0xFEFF;  // en el archivo queda como FF FE
    DWORD bytes = DWORD(text.size() * sizeof(wchar_t)), written = 0;
    bool ok = WriteFile(out, &mark, sizeof(mark), &written, nullptr) && written == sizeof(mark);
    if (ok && bytes) ok = WriteFile(out, text.data(), bytes, &written, nullptr) && written == bytes;
    ok = CloseHandle(out) && ok;
    // El que no existía se crea sin pisar nada: si justo lo creó otra ventana del programa, queda el suyo.
    if (ok) ok = MoveFileExW(temp.c_str(), path.c_str(), existed ? MOVEFILE_REPLACE_EXISTING : 0) != 0;
    if (!ok) DeleteFileW(temp.c_str());
}
