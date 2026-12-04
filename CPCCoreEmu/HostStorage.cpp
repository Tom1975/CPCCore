#include "stdafx.h"
#include "HostStorage.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace
{
   // The names of a path of the medium : '/' or '\' separated, "" and "." skipped. False for "..".
   bool SplitPath(const std::string& path, std::vector<std::string>& names)
   {
      names.clear();
      std::string name;
      for (size_t i = 0; i <= path.size(); i++)
      {
         const char c = (i < path.size()) ? path[i] : '/';
         if (c != '/' && c != '\\')
         {
            name += c;
            continue;
         }
         if (name == "..") return false;
         if (!name.empty() && name != ".") names.push_back(name);
         name.clear();
      }
      return true;
   }

   bool SameNameIgnoringCase(const std::string& a, const std::string& b)
   {
      if (a.size() != b.size()) return false;
      for (size_t i = 0; i < a.size(); i++)
         if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
      return true;
   }

   // 'inside' is the root or below it (both canonical)
   bool Within(const fs::path& root, const fs::path& inside)
   {
      auto r = root.begin(), i = inside.begin();
      for (; r != root.end(); ++r, ++i)
      {
         if (r->empty()) continue;      // trailing separator of the root
         if (i == inside.end() || *r != *i) return false;
      }
      return true;
   }

   int64_t SecondsSince1970(const fs::file_time_type& time)
   {
      // file_time_type has no fixed epoch before C++20 : through the difference with now
      const auto now_file = fs::file_time_type::clock::now();
      const auto now_system = std::chrono::system_clock::now();
      const auto system_time = now_system + std::chrono::duration_cast<std::chrono::system_clock::duration>(time - now_file);
      // The two clocks are read one after the other : to the nearest second
      return std::chrono::round<std::chrono::seconds>(system_time.time_since_epoch()).count();
   }

   bool EntryOf(const fs::path& path, IHostStorage::Entry& entry)
   {
      std::error_code error;
      const fs::file_status status = fs::status(path, error);
      if (error || !fs::exists(status)) return false;
      entry.name = path.filename().u8string();
      entry.directory = fs::is_directory(status);
      entry.size = entry.directory ? 0 : fs::file_size(path, error);
      if (error) entry.size = 0;
      entry.read_only = (status.permissions() & fs::perms::owner_write) == fs::perms::none;
      const fs::file_time_type time = fs::last_write_time(path, error);
      entry.modified = error ? 0 : SecondsSince1970(time);
      return true;
   }
}

///////////////////////////////////////////////////
// Folder

HostFolderStorage::HostFolderStorage(const std::string& folder)
{
   std::error_code error;
   const fs::path root = fs::canonical(fs::u8path(folder), error);
   valid_ = !error && fs::is_directory(root, error);
   if (valid_) root_ = root.u8string();
}

std::string HostFolderStorage::Describe() const
{
   return "folder " + root_;
}

bool HostFolderStorage::Resolve(const std::string& path, bool may_be_new, std::string& host_path) const
{
   if (!valid_) return false;
   std::vector<std::string> names;
   if (!SplitPath(path, names)) return false;
   const fs::path root = fs::u8path(root_);
   fs::path current = root;
   std::error_code error;
   for (size_t i = 0; i < names.size(); i++)
   {
      const bool last = (i + 1 == names.size());
      fs::path next = current / fs::u8path(names[i]);
      if (!fs::exists(next, error))
      {
         // The same name with another case
         bool found = false;
         for (const auto& entry : fs::directory_iterator(current, error))
         {
            if (SameNameIgnoringCase(entry.path().filename().u8string(), names[i]))
            {
               next = entry.path();
               found = true;
               break;
            }
         }
         if (!found && !(last && may_be_new)) return false;
      }
      // A link that leaves the folder is not followed
      if (fs::exists(next, error))
      {
         const fs::path real = fs::canonical(next, error);
         if (error || !Within(root, real)) return false;
      }
      if (!last && !fs::is_directory(next, error)) return false;
      current = next;
   }
   host_path = current.u8string();
   return true;
}

bool HostFolderStorage::List(const std::string& directory, std::vector<Entry>& entries)
{
   entries.clear();
   std::string host;
   std::error_code error;
   if (!Resolve(directory, false, host) || !fs::is_directory(fs::u8path(host), error)) return false;
   const fs::path root = fs::u8path(root_);
   for (const auto& item : fs::directory_iterator(fs::u8path(host), error))
   {
      // The links that leave the folder are not shown
      const fs::path real = fs::canonical(item.path(), error);
      if (error || !Within(root, real)) { error.clear(); continue; }
      Entry entry;
      if (EntryOf(item.path(), entry)) entries.push_back(entry);
   }
   std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
   return !error;
}

bool HostFolderStorage::Stat(const std::string& path, Entry& entry)
{
   std::string host;
   return Resolve(path, false, host) && EntryOf(fs::u8path(host), entry);
}

IHostStorage::Handle HostFolderStorage::Open(const std::string& path, OpenMode mode)
{
   const bool writes = (mode != OpenMode::Read);
   if (writes && read_only_) return kNoHandle;
   const bool may_be_new = (mode == OpenMode::Create || mode == OpenMode::Append);
   std::string host;
   std::error_code error;
   if (!Resolve(path, may_be_new, host) || fs::is_directory(fs::u8path(host), error)) return kNoHandle;

   Handle handle = kNoHandle;
   for (int i = 0; i < kMaxOpenFiles && handle == kNoHandle; i++)
      if (files_[i] == nullptr) handle = i;
   if (handle == kNoHandle) return kNoHandle;

   std::ios::openmode flags = std::ios::binary | std::ios::in;
   switch (mode)
   {
   case OpenMode::Read: break;
   case OpenMode::ReadWrite: flags |= std::ios::out; break;
   case OpenMode::Create: flags = std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc; break;
   case OpenMode::Append:
      if (!fs::exists(fs::u8path(host), error)) std::ofstream(fs::u8path(host), std::ios::binary);
      flags |= std::ios::out;
      break;
   }
   std::unique_ptr<OpenFile> file(new OpenFile());
   file->stream.open(fs::u8path(host), flags);
   if (!file->stream.is_open()) return kNoHandle;
   file->host_path = host;
   file->writable = writes;
   file->append = (mode == OpenMode::Append);
   if (file->append) file->stream.seekg(0, std::ios::end);
   files_[handle] = std::move(file);
   return handle;
}

HostFolderStorage::OpenFile* HostFolderStorage::File(Handle handle)
{
   return (handle >= 0 && handle < kMaxOpenFiles) ? files_[handle].get() : nullptr;
}

int HostFolderStorage::Read(Handle handle, unsigned char* data, int size)
{
   OpenFile* file = File(handle);
   if (file == nullptr || size < 0) return -1;
   file->stream.clear();
   const std::streampos position = file->stream.tellg();
   file->stream.read(reinterpret_cast<char*>(data), size);
   const int read = static_cast<int>(file->stream.gcount());
   file->stream.clear();
   // Reads and writes share the position
   file->stream.seekp(position + std::streamoff(read));
   return read;
}

int HostFolderStorage::Write(Handle handle, const unsigned char* data, int size)
{
   OpenFile* file = File(handle);
   if (file == nullptr || size < 0 || !file->writable || read_only_) return -1;
   file->stream.clear();
   if (file->append) file->stream.seekp(0, std::ios::end);
   else file->stream.seekp(file->stream.tellg());
   file->stream.write(reinterpret_cast<const char*>(data), size);
   if (!file->stream) return -1;
   file->stream.flush();
   file->stream.seekg(file->stream.tellp());
   return size;
}

bool HostFolderStorage::Seek(Handle handle, uint64_t position)
{
   OpenFile* file = File(handle);
   if (file == nullptr) return false;
   file->stream.clear();
   file->stream.seekg(static_cast<std::streamoff>(position));
   file->stream.seekp(static_cast<std::streamoff>(position));
   return static_cast<bool>(file->stream);
}

uint64_t HostFolderStorage::Tell(Handle handle)
{
   OpenFile* file = File(handle);
   if (file == nullptr) return 0;
   file->stream.clear();
   const std::streampos position = file->stream.tellg();
   return position < 0 ? 0 : static_cast<uint64_t>(position);
}

uint64_t HostFolderStorage::Size(Handle handle)
{
   OpenFile* file = File(handle);
   if (file == nullptr) return 0;
   file->stream.clear();
   const std::streampos position = file->stream.tellg();
   file->stream.seekg(0, std::ios::end);
   const std::streampos end = file->stream.tellg();
   file->stream.seekg(position);
   return end < 0 ? 0 : static_cast<uint64_t>(end);
}

bool HostFolderStorage::Resize(Handle handle, uint64_t size)
{
   OpenFile* file = File(handle);
   if (file == nullptr || !file->writable || read_only_) return false;
   file->stream.flush();
   std::error_code error;
   fs::resize_file(fs::u8path(file->host_path), size, error);
   file->stream.clear();
   return !error;
}

bool HostFolderStorage::Close(Handle handle)
{
   if (File(handle) == nullptr) return false;
   files_[handle].reset();
   return true;
}

void HostFolderStorage::CloseAll()
{
   for (auto& file : files_)
      file.reset();
}

bool HostFolderStorage::MakeDirectory(const std::string& path)
{
   std::string host;
   std::error_code error;
   if (read_only_ || !Resolve(path, true, host) || fs::exists(fs::u8path(host), error)) return false;
   return fs::create_directory(fs::u8path(host), error) && !error;
}

bool HostFolderStorage::Remove(const std::string& path)
{
   std::string host;
   std::error_code error;
   std::vector<std::string> names;
   // Not the root itself
   if (read_only_ || !SplitPath(path, names) || names.empty() || !Resolve(path, false, host)) return false;
   return fs::remove(fs::u8path(host), error) && !error;
}

bool HostFolderStorage::Rename(const std::string& from, const std::string& to)
{
   std::string host_from, host_to;
   std::error_code error;
   std::vector<std::string> names;
   if (read_only_ || !SplitPath(from, names) || names.empty() || !Resolve(from, false, host_from)) return false;
   if (!SplitPath(to, names) || names.empty() || !Resolve(to, true, host_to)) return false;
   // An existing destination is not replaced (unless it is the same file with another case)
   if (fs::exists(fs::u8path(host_to), error) && !fs::equivalent(fs::u8path(host_from), fs::u8path(host_to), error))
      return false;
   fs::rename(fs::u8path(host_from), fs::u8path(host_to), error);
   return !error;
}

bool HostFolderStorage::SetModified(const std::string& path, int64_t modified)
{
   std::string host;
   if (read_only_ || !Resolve(path, false, host)) return false;
   // Through the difference with now, as SecondsSince1970
   const auto now_file = fs::file_time_type::clock::now();
   const auto now_system = std::chrono::system_clock::now();
   const auto wanted = std::chrono::system_clock::time_point(std::chrono::seconds(modified));
   const auto time = now_file + std::chrono::duration_cast<fs::file_time_type::duration>(wanted - now_system);
   std::error_code error;
   fs::last_write_time(fs::u8path(host), time, error);
   return !error;
}

bool HostFolderStorage::SetFileReadOnly(const std::string& path, bool read_only)
{
   std::string host;
   if (read_only_ || !Resolve(path, false, host)) return false;
   // Protected : nobody may write ; unprotected : the owner may write again
   const fs::perms bits = read_only ? (fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write)
                                    : fs::perms::owner_write;
   std::error_code error;
   fs::permissions(fs::u8path(host), bits, read_only ? fs::perm_options::remove : fs::perm_options::add, error);
   return !error;
}

uint64_t HostFolderStorage::FreeSpace()
{
   std::error_code error;
   const fs::space_info space = fs::space(fs::u8path(root_), error);
   return error ? 0 : space.available;
}

uint64_t HostFolderStorage::TotalSpace()
{
   std::error_code error;
   const fs::space_info space = fs::space(fs::u8path(root_), error);
   return error ? 0 : space.capacity;
}

///////////////////////////////////////////////////
// Image

HostImageStorage::HostImageStorage(const std::string& file, bool read_only) : file_(file)
{
   read_only_ = read_only;
   std::error_code error;
   const fs::path path = fs::u8path(file);
   const uintmax_t size = fs::file_size(path, error);
   if (error || size < kSectorSize) return;
   const bool writable = (fs::status(path, error).permissions() & fs::perms::owner_write) != fs::perms::none;
   if (!writable) read_only_ = true;
   stream_.open(path, std::ios::binary | std::ios::in | (read_only_ ? std::ios::openmode() : std::ios::out));
   if (!stream_.is_open()) return;
   sectors_ = size / kSectorSize;
   valid_ = true;
}

std::string HostImageStorage::Describe() const
{
   return "image " + file_;
}

bool HostImageStorage::ReadSectors(uint64_t first, unsigned int count, unsigned char* data)
{
   if (!valid_ || first >= sectors_ || count > sectors_ - first) return false;
   stream_.clear();
   stream_.seekg(static_cast<std::streamoff>(first * kSectorSize));
   stream_.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(count) * kSectorSize);
   return static_cast<bool>(stream_);
}

bool HostImageStorage::WriteSectors(uint64_t first, unsigned int count, const unsigned char* data)
{
   if (!valid_ || read_only_ || first >= sectors_ || count > sectors_ - first) return false;
   stream_.clear();
   stream_.seekp(static_cast<std::streamoff>(first * kSectorSize));
   stream_.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(count) * kSectorSize);
   stream_.flush();
   return static_cast<bool>(stream_);
}
