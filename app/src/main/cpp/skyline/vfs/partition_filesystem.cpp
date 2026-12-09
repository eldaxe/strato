// SPDX-License-Identifier: MPL-2.0
// Copyright © 2020 Skyline Team and Contributors (https://github.com/skyline-emu/)

#include "region_backing.h"
#include "partition_filesystem.h"

namespace skyline::vfs {
    PartitionFileSystem::PartitionFileSystem(const std::shared_ptr<Backing> &backing) : FileSystem(), backing(backing) {
        header = backing->Read<FsHeader>();

        if (header.magic == util::MakeMagic<u32>("PFS0"))
            hashed = false;
        else if (header.magic == util::MakeMagic<u32>("HFS0"))
            hashed = true;
        else
            throw exception("Invalid filesystem magic: {}", header.magic);

        size_t entrySize{hashed ? sizeof(HashedFileEntry) : sizeof(PartitionFileEntry)};

        // The header fields come straight from the file being parsed, so validate them against the
        // backing before trusting them. An out-of-range file count or string table size would drive
        // reads and a vector allocation from corrupt data, and a per-entry string table offset past
        // the end of the table made std::string read through a wild pointer (a SIGSEGV while an NSP
        // was being scanned in NspLoader) instead of failing with a clean, catchable exception
        if (header.numFiles > (backing->size - sizeof(FsHeader)) / entrySize)
            throw exception("Partition filesystem file count is out of range: {} files in a 0x{:X} byte backing", header.numFiles, backing->size);

        size_t stringTableOffset{sizeof(FsHeader) + (header.numFiles * entrySize)};
        if (stringTableOffset > backing->size || header.stringTableSize > backing->size - stringTableOffset)
            throw exception("Partition filesystem string table is out of range: offset 0x{:X}, size 0x{:X}, backing size 0x{:X}", stringTableOffset, header.stringTableSize, backing->size);
        fileDataOffset = stringTableOffset + header.stringTableSize;

        std::vector<char> stringTable(header.stringTableSize + 1);
        backing->Read(span(stringTable).first(header.stringTableSize), stringTableOffset);
        stringTable[header.stringTableSize] = 0;

        for (u32 i{}; i < header.numFiles; i++) {
            auto entry{backing->Read<PartitionFileEntry>(sizeof(FsHeader) + (i * entrySize))};

            if (entry.stringTableOffset >= header.stringTableSize)
                throw exception("Partition filesystem entry name offset is out of range: {} in a 0x{:X} byte string table", entry.stringTableOffset, header.stringTableSize);

            std::string name(&stringTable[entry.stringTableOffset]);
            fileMap.emplace(name, entry);
        }
    }

    std::shared_ptr<Backing> PartitionFileSystem::OpenFileImpl(const std::string &path, Backing::Mode mode) {
        try {
            auto &entry{fileMap.at(path)};
            return std::make_shared<RegionBacking>(backing, fileDataOffset + entry.offset, entry.size, mode);
        } catch (std::out_of_range &e) {
            return nullptr;
        }
    }

    std::optional<Directory::EntryType> PartitionFileSystem::GetEntryTypeImpl(const std::string &path) {
        if (fileMap.count(path))
            return Directory::EntryType::File;

        return std::nullopt;
    }

    std::shared_ptr<Directory> PartitionFileSystem::OpenDirectoryImpl(const std::string &path, Directory::ListMode listMode) {
        // PFS doesn't have directories
        if (!path.empty())
            return nullptr;

        std::vector<Directory::Entry> fileList;
        for (const auto &file : fileMap)
            fileList.emplace_back(Directory::Entry{file.first, Directory::EntryType::File, file.second.size});

        return std::make_shared<PartitionFileSystemDirectory>(fileList, listMode);
    }

    PartitionFileSystemDirectory::PartitionFileSystemDirectory(std::vector<Entry> fileList, ListMode listMode) : Directory(listMode), fileList(std::move(fileList)) {}

    std::vector<Directory::Entry> PartitionFileSystemDirectory::Read() {
        if (listMode.file)
            return fileList;
        else
            return std::vector<Entry>();
    }
}
