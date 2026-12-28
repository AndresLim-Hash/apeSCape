// Instalador propio de apeSCape para Windows. Un solo .exe con el VST3, el CLAP y el manual dentro.
//
//   apeSCape-Setup-x.y.z.exe                  instala (pide permiso de administrador)
//   ... /silencioso                           sin ventanas
//   ... /desinstalar                          quita todo menos los presets del usuario
//   ... /carpeta "C:\ruta"                    instala bajo esa carpeta, sin permisos ni registro (para pruebas)
//
// MASTER LINK (dispositivo de Max for Live) va a la carpeta del programa y a la User Library de Ableton Live. Esa copia la
// comparten varios plugins: solo se cambia por una más nueva, y no se quita al desinstalar.
//
// Códigos de salida: 0 correcto, 1 cancelado, 2 error. Deja un registro en %TEMP%\apeSCape-instalacion.log.

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdio>
#include <cstring>
#include <utility>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "resource.h"

namespace fs = std::filesystem;

namespace
{
const wchar_t* const appName = L"apeSCape";
const wchar_t* const version = APE_VERSION_W;
const wchar_t* const uninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Blackpanda apeSCape";
const wchar_t* const uninstallerName = L"Desinstalar apeSCape.exe";
const wchar_t* const brandFolder = L"Blackpanda";

std::ofstream logFile;

void log (const std::wstring& line)
{
    if (! logFile.is_open())
        return;
    const int size = WideCharToMultiByte (CP_UTF8, 0, line.c_str(), (int) line.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8 ((size_t) size, '\0');
    WideCharToMultiByte (CP_UTF8, 0, line.c_str(), (int) line.size(), utf8.data(), size, nullptr, nullptr);
    logFile << utf8 << "\n";
    logFile.flush();
}

std::wstring knownFolder (REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    std::wstring result;
    if (SUCCEEDED (SHGetKnownFolderPath (id, 0, nullptr, &raw)))
        result = raw;
    CoTaskMemFree (raw);
    return result;
}

void openLog (bool append)
{
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW (MAX_PATH, temp);
    logFile.open (fs::path (temp) / L"apeSCape-instalacion.log", append ? std::ios::app : std::ios::trunc);
}

std::wstring ownPath()
{
    wchar_t buffer[MAX_PATH * 4] = {};
    GetModuleFileNameW (nullptr, buffer, (DWORD) std::size (buffer));
    return buffer;
}

bool isElevated()
{
    HANDLE token = nullptr;
    if (! OpenProcessToken (GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation {};
    DWORD size = 0;
    const bool ok = GetTokenInformation (token, TokenElevation, &elevation, sizeof (elevation), &size) != 0;
    CloseHandle (token);
    return ok && elevation.TokenIsElevated != 0;
}

/** Se vuelve a lanzar a sí mismo como administrador con los mismos argumentos y espera a que termine. */
int relaunchElevated (const std::wstring& arguments)
{
    const auto path = ownPath();
    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof (info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = path.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (! ShellExecuteExW (&info) || info.hProcess == nullptr)
        return 1;                                   // el usuario ha dicho que no al permiso
    WaitForSingleObject (info.hProcess, INFINITE);
    DWORD code = 2;
    GetExitCodeProcess (info.hProcess, &code);
    CloseHandle (info.hProcess);
    return (int) code;
}

struct Targets
{
    fs::path vst3Bundle, clapFile, appFolder;
    fs::path library;          // la User Library de Live en las pruebas; vacía: la de verdad
    fs::path oldVst3Bundle, oldClapFile;      // donde lo dejaban las versiones anteriores (sueltos en la raíz): se retiran
    bool system = true;        // false: carpeta de pruebas, sin registro
};

Targets targetsFor (const std::wstring& testFolder)
{
    Targets t;
    if (! testFolder.empty())
    {
        const fs::path base (testFolder);
        t.vst3Bundle = base / L"VST3" / brandFolder / L"apeSCape.vst3";
        t.clapFile = base / L"CLAP" / brandFolder / L"apeSCape.clap";
        t.appFolder = base / brandFolder / L"apeSCape";
        t.oldVst3Bundle = base / L"VST3" / L"apeSCape.vst3";
        t.oldClapFile = base / L"CLAP" / L"apeSCape.clap";
        t.system = false;
        t.library = base / L"User Library";
        return t;
    }
    // Todos los plugins de la marca van juntos en una subcarpeta «Blackpanda» de cada carpeta de plugins.
    const fs::path common (knownFolder (FOLDERID_ProgramFilesCommon)), programs (knownFolder (FOLDERID_ProgramFiles));
    t.vst3Bundle = common / L"VST3" / brandFolder / L"apeSCape.vst3";
    t.clapFile = common / L"CLAP" / brandFolder / L"apeSCape.clap";
    t.appFolder = programs / brandFolder / L"apeSCape";
    t.oldVst3Bundle = common / L"VST3" / L"apeSCape.vst3";
    t.oldClapFile = common / L"CLAP" / L"apeSCape.clap";
    return t;
}

/** Escribe un recurso del instalador en un archivo. Devuelve los bytes escritos, o -1 si falla. */
long long writeResource (int id, const fs::path& target)
{
    const HRSRC found = FindResourceW (nullptr, MAKEINTRESOURCEW (id), RT_RCDATA);
    if (found == nullptr)
        return -1;
    const HGLOBAL loaded = LoadResource (nullptr, found);
    const auto* data = static_cast<const char*> (LockResource (loaded));
    const DWORD size = SizeofResource (nullptr, found);
    if (data == nullptr || size == 0)
        return -1;

    std::error_code error;
    fs::create_directories (target.parent_path(), error);
    // Primero a un archivo temporal: si el DAW tiene abierto el plugin, el original queda intacto.
    const fs::path temporary = target.wstring() + L".nuevo";
    {
        std::ofstream out (temporary, std::ios::binary | std::ios::trunc);
        if (! out)
            return -1;
        out.write (data, (std::streamsize) size);
        if (! out)
            return -1;
    }
    if (! MoveFileExW (temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        fs::remove (temporary, error);
        return -1;
    }
    return (long long) size;
}

void setRegistryString (HKEY key, const wchar_t* name, const std::wstring& value)
{
    RegSetValueExW (key, name, 0, REG_SZ, reinterpret_cast<const BYTE*> (value.c_str()), (DWORD) ((value.size() + 1) * sizeof (wchar_t)));
}

void setRegistryNumber (HKEY key, const wchar_t* name, DWORD value)
{
    RegSetValueExW (key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*> (&value), sizeof (value));
}

/** La User Library de las preferencias del Live usado más recientemente (Library.cfg) o, si no hay, la de siempre en Documentos. */
fs::path liveLibrary()
{
    std::error_code error;
    fs::path newest;
    fs::file_time_type newestTime {};
    for (fs::directory_iterator it (fs::path (knownFolder (FOLDERID_RoamingAppData)) / L"Ableton", error), end; ! error && it != end; it.increment (error))
    {
        const auto file = it->path() / L"Preferences" / L"Library.cfg";
        std::error_code missing;
        const auto time = fs::last_write_time (file, missing);
        if (it->path().filename().wstring().rfind (L"Live", 0) == 0 && ! missing && (newest.empty() || time > newestTime))
        {
            newest = file;
            newestTime = time;
        }
    }
    if (! newest.empty())
    {
        std::ifstream in (newest, std::ios::binary);
        const std::string text ((std::istreambuf_iterator<char> (in)), {});
        const auto from = text.find ("<UserLibrary>");
        const auto value = [&] (const std::string& key)
        {
            const auto mark = "<" + key + " Value=\"";
            const auto at = from == std::string::npos ? from : text.find (mark, from);
            if (at == std::string::npos)
                return std::wstring();
            const auto start = at + mark.size();
            auto found = text.substr (start, text.find ('"', start) - start);
            for (const auto& [code, letter] : { std::pair { "&apos;", "'" }, std::pair { "&amp;", "&" } })
                for (size_t p = 0; (p = found.find (code, p)) != std::string::npos; ++p)
                    found.replace (p, strlen (code), letter);
            std::wstring wide ((size_t) MultiByteToWideChar (CP_UTF8, 0, found.data(), (int) found.size(), nullptr, 0), L'\0');
            MultiByteToWideChar (CP_UTF8, 0, found.data(), (int) found.size(), wide.data(), (int) wide.size());
            return wide;
        };
        // La biblioteca es la carpeta ProjectName dentro de ProjectPath
        const fs::path folder (value ("ProjectPath")), name (value ("ProjectName"));
        if (! folder.empty() && ! name.empty() && fs::is_directory (folder / name, error))
            return (folder / name).make_preferred();
        if (! folder.empty() && fs::is_directory (folder, error))
            return fs::path (folder).make_preferred();
    }
    return fs::path (knownFolder (FOLDERID_Documents)) / L"Ableton" / L"User Library";
}

/** La fecha de esta versión del dispositivo (fecha.txt, hora local): dice si la copia que hay es más nueva. */
bool masterLinkDate (FILETIME& result)
{
    const HRSRC found = FindResourceW (nullptr, MAKEINTRESOURCEW (IDR_MASTERLINK_DATE), RT_RCDATA);
    if (found == nullptr)
        return false;
    const std::string text (static_cast<const char*> (LockResource (LoadResource (nullptr, found))), SizeofResource (nullptr, found));
    SYSTEMTIME local {}, utc {};
    if (std::sscanf (text.c_str(), "%hu-%hu-%hu %hu:%hu:%hu", &local.wYear, &local.wMonth, &local.wDay, &local.wHour, &local.wMinute, &local.wSecond) != 6)
        return false;
    return TzSpecificLocalTimeToSystemTime (nullptr, &local, &utc) && SystemTimeToFileTime (&utc, &result);
}

unsigned long long ticks (const FILETIME& t) { return ((unsigned long long) t.dwHighDateTime << 32) | t.dwLowDateTime; }

bool setDate (const fs::path& file, const FILETIME& date)
{
    const HANDLE handle = CreateFileW (file.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const bool ok = SetFileTime (handle, nullptr, nullptr, &date) != 0;
    CloseHandle (handle);
    return ok;
}

/** Pone MASTER LINK donde lo enseña el navegador de Live. Que falle no estropea la instalación: queda la copia de la carpeta del programa. */
bool installMasterLink (const Targets& t)
{
    const fs::path target = (t.library.empty() ? liveLibrary() : t.library) / L"Presets" / L"MIDI Effects" / L"Max MIDI Effect" / L"MASTER LINK.amxd";
    FILETIME ours {};
    if (! masterLinkDate (ours))
        return false;
    WIN32_FILE_ATTRIBUTE_DATA existing {};
    if (GetFileAttributesExW (target.c_str(), GetFileExInfoStandard, &existing) && ticks (existing.ftLastWriteTime) + 20000000ull >= ticks (ours))     // 2 s de margen
    {
        log (L"IGUAL " + target.wstring() + L"  (ya hay uno igual o más nuevo)");
        return true;
    }
    const bool ok = writeResource (IDR_MASTERLINK, target) > 0 && setDate (target, ours);
    log (std::wstring (ok ? L"OK    " : L"AVISO no se ha podido escribir ") + target.wstring());
    return ok;
}

std::wstring install (const Targets& t)
{
    struct Item { int id; fs::path target; const wchar_t* what; };
    const std::vector<Item> items = {
        { IDR_VST3_BINARY, t.vst3Bundle / L"Contents" / L"x86_64-win" / L"apeSCape.vst3", L"VST3" },
        { IDR_VST3_MODULEINFO, t.vst3Bundle / L"Contents" / L"Resources" / L"moduleinfo.json", L"VST3 (descripción)" },
        { IDR_CLAP_BINARY, t.clapFile, L"CLAP" },
        { IDR_MANUAL, t.appFolder / L"Manual-apeSCape.pdf", L"manual" },
        { IDR_MASTERLINK, t.appFolder / L"MASTER LINK" / L"MASTER LINK.amxd", L"dispositivo MASTER LINK" },
        { IDR_MASTERLINK_README, t.appFolder / L"MASTER LINK" / L"LEEME.txt", L"texto de MASTER LINK" },
    };

    long long total = 0;
    for (const auto& item : items)
    {
        const long long written = writeResource (item.id, item.target);
        log (std::wstring (written >= 0 ? L"OK    " : L"FALLO ") + item.target.wstring() + L"  (" + std::to_wstring (written) + L" bytes)");
        if (written < 0)
            return std::wstring (L"No se ha podido escribir el ") + item.what + L":\n" + item.target.wstring()
                 + L"\n\nSi tu DAW está abierto, ciérralo y vuelve a intentarlo.";
        total += written;
    }

    FILETIME date {};
    if (masterLinkDate (date))
        setDate (t.appFolder / L"MASTER LINK" / L"MASTER LINK.amxd", date);

    // Copias de versiones anteriores fuera de la carpeta de la marca: se quitan, o el DAW vería el plugin dos veces.
    std::error_code error;
    for (const auto& old : { t.oldVst3Bundle, t.oldClapFile })
        if (fs::exists (old))
        {
            fs::remove_all (old, error);
            log (std::wstring (fs::exists (old) ? L"AVISO no se ha podido quitar la copia antigua " : L"QUITADA copia antigua ") + old.wstring());
            if (fs::exists (old))
                return L"Hay una copia antigua que no se ha podido quitar:\n" + old.wstring() + L"\n\nSi tu DAW está abierto, ciérralo y vuelve a intentarlo.";
        }

    // El desinstalador es una copia de este mismo programa.
    const fs::path uninstaller = t.appFolder / uninstallerName;
    if (fs::path (ownPath()) != uninstaller)
        CopyFileW (ownPath().c_str(), uninstaller.c_str(), FALSE);
    log (L"OK    " + uninstaller.wstring());

    if (t.system)
    {
        HKEY key = nullptr;
        RegDeleteKeyExW (HKEY_LOCAL_MACHINE, uninstallKey, KEY_WOW64_64KEY, 0);     // se rehace entera (también corrige el nombre de versiones anteriores)
        if (RegCreateKeyExW (HKEY_LOCAL_MACHINE, uninstallKey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr) == ERROR_SUCCESS)
        {
            setRegistryString (key, L"DisplayName", std::wstring (appName) + L" " + version);
            setRegistryString (key, L"DisplayVersion", version);
            setRegistryString (key, L"Publisher", L"Blackpanda");
            setRegistryString (key, L"InstallLocation", t.appFolder.wstring());
            setRegistryString (key, L"UninstallString", L"\"" + uninstaller.wstring() + L"\" /desinstalar");
            setRegistryString (key, L"QuietUninstallString", L"\"" + uninstaller.wstring() + L"\" /desinstalar /silencioso");
            setRegistryNumber (key, L"NoModify", 1);
            setRegistryNumber (key, L"NoRepair", 1);
            setRegistryNumber (key, L"EstimatedSize", (DWORD) (total / 1024));
            RegCloseKey (key);
            log (L"OK    registro de desinstalación");
        }
        else
            log (L"AVISO no se ha podido escribir el registro de desinstalación");
    }
    return {};
}

std::wstring uninstall (const Targets& t)
{
    std::error_code error;
    std::wstring problems;
    const auto removeItem = [&] (const fs::path& path)
    {
        error.clear();
        fs::remove_all (path, error);
        const bool gone = ! fs::exists (path);
        log (std::wstring (gone ? L"QUITADO " : L"FALLO   ") + path.wstring());
        if (! gone)
            problems += path.wstring() + L"\n";
    };
    removeItem (t.vst3Bundle);
    removeItem (t.clapFile);
    removeItem (t.appFolder / L"Manual-apeSCape.pdf");
    removeItem (t.appFolder / L"MASTER LINK");       // la de la User Library se queda: la usan otros plugins
    removeItem (t.oldVst3Bundle);
    removeItem (t.oldClapFile);
    // Las carpetas de la marca solo se quitan si quedan vacías: pueden tener otros plugins de Blackpanda.
    fs::remove (t.vst3Bundle.parent_path(), error);
    fs::remove (t.clapFile.parent_path(), error);

    if (t.system)
    {
        RegDeleteKeyExW (HKEY_LOCAL_MACHINE, uninstallKey, KEY_WOW64_64KEY, 0);
        log (L"QUITADO registro de desinstalación");
    }

    // El desinstalador no puede borrarse mientras se ejecuta: si es este mismo programa, Windows lo quita al reiniciar.
    const fs::path uninstaller = t.appFolder / uninstallerName;
    if (fs::exists (uninstaller))
    {
        if (fs::equivalent (uninstaller, fs::path (ownPath()), error))
        {
            // Un proceso aparte espera un par de segundos a que este termine y borra el archivo y las carpetas vacías.
            std::wstring command = L"cmd.exe /c ping -n 3 127.0.0.1 >nul & del /f /q \"" + uninstaller.wstring() + L"\" & rmdir \""
                                 + t.appFolder.wstring() + L"\" & rmdir \"" + t.appFolder.parent_path().wstring() + L"\"";
            STARTUPINFOW startup {};
            startup.cb = sizeof (startup);
            PROCESS_INFORMATION process {};
            if (CreateProcessW (nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &startup, &process))
            {
                CloseHandle (process.hThread);
                CloseHandle (process.hProcess);
                log (L"QUITADO (en unos segundos) " + uninstaller.wstring());
            }
            else
            {
                MoveFileExW (uninstaller.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                log (L"PENDIENTE (al reiniciar) " + uninstaller.wstring());
            }
        }
        else
        {
            fs::remove (uninstaller, error);
            fs::remove (t.appFolder, error);                    // solo si ha quedado vacía
            fs::remove (t.appFolder.parent_path(), error);
            log (L"QUITADO " + uninstaller.wstring());
        }
    }

    if (! problems.empty())
        return L"No se ha podido quitar:\n" + problems + L"\nSi tu DAW está abierto, ciérralo y vuelve a intentarlo.";
    return {};
}
}

int WINAPI wWinMain (HINSTANCE, HINSTANCE, PWSTR commandLine, int)
{
    int count = 0;
    LPWSTR* arguments = CommandLineToArgvW (GetCommandLineW(), &count);
    bool silent = false, remove = false, elevatedCopy = false;
    std::wstring testFolder;
    for (int i = 1; i < count; ++i)
    {
        const std::wstring argument = arguments[i];
        if (argument == L"/silencioso")
            silent = true;
        else if (argument == L"/desinstalar")
            remove = true;
        else if (argument == L"/elevado")
            elevatedCopy = true;
        else if (argument == L"/carpeta" && i + 1 < count)
            testFolder = arguments[++i];
    }
    LocalFree (arguments);

    const auto targets = targetsFor (testFolder);
    const std::wstring title = std::wstring (appName) + L" " + version;

    // La pregunta se hace antes de pedir el permiso; la copia con permisos hace el trabajo y solo habla si algo falla.
    if (targets.system && ! isElevated())
    {
        if (! silent)
        {
            const std::wstring question = remove
                ? title + L"\n\nSe va a desinstalar apeSCape de este equipo.\nTus presets (Documentos\\Blackpanda\\apeSCape) no se tocan.\n\n¿Continuar?"
                : title + L" · Blackpanda\n\nSe va a instalar:\n\n  VST3:  " + targets.vst3Bundle.wstring() + L"\n  CLAP:  " + targets.clapFile.wstring()
                        + L"\n  Manual:  " + targets.appFolder.wstring()
                        + L"\n  MASTER LINK, para Ableton Live:  tu User Library\n\nCierra tu DAW antes de continuar.\n\n¿Instalar?";
            if (MessageBoxW (nullptr, question.c_str(), title.c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 1;
        }
        const int code = relaunchElevated (std::wstring (commandLine != nullptr ? commandLine : L"") + L" /elevado");
        // Aquí y no en la copia con permisos: si los da otra cuenta, la User Library seguiría siendo la de quien instala.
        if (code == 0 && ! remove)
        {
            openLog (true);
            installMasterLink (targets);
        }
        if (! silent)
        {
            if (code == 0)
                MessageBoxW (nullptr, remove ? L"apeSCape se ha desinstalado."
                                             : L"apeSCape se ha instalado.\n\nVuelve a escanear los plugins en tu DAW.\nEl manual está en la carpeta Blackpanda, dentro de Archivos de programa."
                                               L"\n\nEn Ableton Live, para disparar con tu pista de bombo, busca MASTER LINK en el navegador y ponlo en una pista MIDI. Hace falta Max for Live.",
                             title.c_str(), MB_OK | MB_ICONINFORMATION);
            else if (code == 1)
                MessageBoxW (nullptr, L"No se ha hecho ningún cambio: hace falta el permiso de administrador.", title.c_str(), MB_OK | MB_ICONWARNING);
            // Con código 2 el mensaje de error ya lo ha mostrado la copia elevada.
        }
        return code;
    }

    openLog (false);
    log (title + (remove ? L" · desinstalar" : L" · instalar") + (targets.system ? L"" : L" · carpeta de pruebas"));

    const std::wstring error = remove ? uninstall (targets) : install (targets);
    if (error.empty() && ! remove && ! elevatedCopy)
        installMasterLink (targets);
    log (error.empty() ? L"RESULTADO correcto" : L"RESULTADO error: " + error);
    if (! error.empty())
    {
        if (! silent)
            MessageBoxW (nullptr, error.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
        return 2;
    }
    return 0;
}
