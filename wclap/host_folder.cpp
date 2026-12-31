#include "host_folder.h"

#include <wasi/api.h>

#include <vector>

// circuit_forge_memfs answers the calls of the C library, these go to the host
extern "C"
{
decltype (__wasi_fd_prestat_get) __real___wasi_fd_prestat_get;
decltype (__wasi_fd_prestat_dir_name) __real___wasi_fd_prestat_dir_name;
decltype (__wasi_fd_close) __real___wasi_fd_close;
decltype (__wasi_fd_read) __real___wasi_fd_read;
decltype (__wasi_fd_write) __real___wasi_fd_write;
decltype (__wasi_fd_readdir) __real___wasi_fd_readdir;
decltype (__wasi_path_open) __real___wasi_path_open;
decltype (__wasi_path_filestat_get) __real___wasi_path_filestat_get;
decltype (__wasi_path_create_directory) __real___wasi_path_create_directory;
decltype (__wasi_path_unlink_file) __real___wasi_path_unlink_file;
decltype (__wasi_path_rename) __real___wasi_path_rename;
}

namespace
{
constexpr juce::int64 maxFileBytes = 512 << 20;

struct Descriptor
{
    ~Descriptor()
    {
        if (fd >= 0)
            __real___wasi_fd_close (fd);
    }
    int fd = -1;
};

/** Hosts differ in the rights they know: these are the ones the calls below need. */
bool open (Descriptor& d, int folder, const juce::String& path, __wasi_lookupflags_t lookup, __wasi_oflags_t flags, __wasi_rights_t rights)
{
    __wasi_fd_t fd = 0;
    if (__real___wasi_path_open (folder, lookup, path.toRawUTF8(), flags, rights, rights, 0, &fd) != __WASI_ERRNO_SUCCESS)
        return false;
    d.fd = (int) fd;
    return true;
}
} // namespace

HostFolder::HostFolder (const juce::String& name) : root (name)
{
    for (int fd = 3; fd < 32; ++fd)
    {
        __wasi_prestat_t info {};
        if (__real___wasi_fd_prestat_get (fd, &info) != __WASI_ERRNO_SUCCESS)
            break;
        std::vector<char> path (info.u.dir.pr_name_len + 1, 0);
        if (__real___wasi_fd_prestat_dir_name (fd, reinterpret_cast<uint8_t*> (path.data()), info.u.dir.pr_name_len) == __WASI_ERRNO_SUCCESS
            && juce::String::fromUTF8 (path.data()).trimCharactersAtEnd ("/") == "/presets")
            descriptor = fd;
    }
    if (exists())
        __real___wasi_path_create_directory (descriptor, root.toRawUTF8());
}

std::map<juce::String, juce::int64> HostFolder::list() const
{
    std::map<juce::String, juce::int64> files;
    if (exists())
        list ({}, 0, files);
    return files;
}

void HostFolder::list (const juce::String& folder, int depth, std::map<juce::String, juce::int64>& files) const
{
    Descriptor d;
    if (depth > 8 || ! open (d, descriptor, root + (folder.isEmpty() ? "" : "/" + folder), 0, __WASI_OFLAGS_DIRECTORY, __WASI_RIGHTS_FD_READDIR))
        return;

    std::vector<uint8_t> buffer (8192);
    juce::StringArray names;
    for (__wasi_dircookie_t cookie = 0;;)
    {
        __wasi_size_t used = 0;
        if (__real___wasi_fd_readdir (d.fd, buffer.data(), buffer.size(), cookie, &used) != __WASI_ERRNO_SUCCESS)
            break;
        size_t at = 0;
        const auto before = cookie;
        while (at + sizeof (__wasi_dirent_t) <= used)
        {
            __wasi_dirent_t entry;
            std::memcpy (&entry, buffer.data() + at, sizeof (entry));
            if (at + sizeof (entry) + entry.d_namlen > used)
                break; // the rest comes with the next call
            names.add (juce::String::fromUTF8 (reinterpret_cast<const char*> (buffer.data() + at + sizeof (entry)), (int) entry.d_namlen));
            at += sizeof (entry) + entry.d_namlen;
            cookie = entry.d_next;
        }
        if (used < buffer.size() || cookie == before)
            break;
    }

    for (const auto& name : names)
    {
        const auto path = folder.isEmpty() ? name : folder + "/" + name;
        __wasi_filestat_t info {};
        if (name == "." || name == ".." || name.endsWith (".writing")
            || __real___wasi_path_filestat_get (descriptor, 0, (root + "/" + path).toRawUTF8(), &info) != __WASI_ERRNO_SUCCESS)
            continue;
        if (info.filetype == __WASI_FILETYPE_DIRECTORY)
            list (path, depth + 1, files);
        else if (info.filetype == __WASI_FILETYPE_REGULAR_FILE && (juce::int64) info.size <= maxFileBytes)
            files[path] = (juce::int64) info.size;
    }
}

bool HostFolder::read (const juce::String& path, juce::MemoryBlock& contents) const
{
    Descriptor d;
    if (! exists() || ! open (d, descriptor, root + "/" + path, 0, 0, __WASI_RIGHTS_FD_READ))
        return false;

    std::vector<uint8_t> buffer (1 << 16);
    contents.reset();
    while ((juce::int64) contents.getSize() <= maxFileBytes)
    {
        const __wasi_iovec_t part { buffer.data(), buffer.size() };
        __wasi_size_t done = 0;
        if (__real___wasi_fd_read (d.fd, &part, 1, &done) != __WASI_ERRNO_SUCCESS)
            return false;
        if (done == 0)
            return true;
        contents.append (buffer.data(), done);
    }
    return false;
}

bool HostFolder::write (const juce::String& path, const juce::MemoryBlock& contents) const
{
    if (! exists())
        return false;

    const auto target = root + "/" + path, temporary = target + ".writing";
    for (int i = root.length() + 1; (i = target.indexOfChar (i, '/')) >= 0; ++i)
        __real___wasi_path_create_directory (descriptor, target.substring (0, i).toRawUTF8());

    bool complete = false;
    {
        Descriptor d;
        if (! open (d, descriptor, temporary, 0, __WASI_OFLAGS_CREAT | __WASI_OFLAGS_TRUNC, __WASI_RIGHTS_FD_WRITE))
            return false;
        size_t at = 0;
        while (at < contents.getSize())
        {
            const __wasi_ciovec_t part { static_cast<const uint8_t*> (contents.getData()) + at, juce::jmin ((size_t) (1 << 20), contents.getSize() - at) };
            __wasi_size_t done = 0;
            if (__real___wasi_fd_write (d.fd, &part, 1, &done) != __WASI_ERRNO_SUCCESS || done == 0)
                break;
            at += done;
        }
        complete = at == contents.getSize();
    }
    if (complete && __real___wasi_path_rename (descriptor, temporary.toRawUTF8(), descriptor, target.toRawUTF8()) == __WASI_ERRNO_SUCCESS)
        return true;
    __real___wasi_path_unlink_file (descriptor, temporary.toRawUTF8());
    return false;
}

void HostFolder::remove (const juce::String& path) const
{
    if (exists())
        __real___wasi_path_unlink_file (descriptor, (root + "/" + path).toRawUTF8());
}
