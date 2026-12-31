/*
	Copyright 2026 The Hollycast Authors

	This file is part of Hollycast.
	https://github.com/OrangeFox86/Hollycast

	Hollycast is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 2 of the License, or
	(at your option) any later version.

	Hollycast is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with Hollycast.  If not, see <https://www.gnu.org/licenses/>.
*/

#pragma once
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <variant>
#include <vector>
#include "oslib/storage.h"
#include "hw/maple/maple_devs.h"
#include "hw/maple/maple_if.h"
#include "types.h"
#include "stdclass.h"

namespace vmufs
{
    // General pattern in this file:
    // - 'FileSystem' internally caches blocks from the underlying device. Its associated APIs can pass around pointers to those blocks.
    // - 'VMSFile' internally caches content of a .vmi+.vms file pair.
    // - Other classes are thin wrappers around the above types or pointers to memory owned by the above types. They can be passed by value if desired.
    // - Other class methods allow interpreting the data. Conversion is performed "on demand".

    class VMSHeader;
    class DirectoryEntry;
    class VMSData;
    class WriteTask;
    class FATBlock;
    class RootBlock;
    class DirectoryTable;

    static constexpr int VolumeSizeBytes = 128 * 1024; // 128kb
    static constexpr int BlockSize = 0x200; // 512b
    static constexpr int BlocksCount = VolumeSizeBytes / BlockSize; // 256

    enum class CopyExpectation
    {
        IOError,
        NotSupported,
        InsufficientSpace,
        WillOverwrite,
        Valid,
    };

    class FileSystem
    {
        friend WriteTask;

        //! Controller port between A=0 and D=3 of the associated maple device.
        const int bus;

        //! Port between 0 and 1 of the associated maple device.
        const int port;

        //! Underlying maple device. Can be null. We try to treat this as a black box which we talk to via 'RawDma()'.
        // Note: the device can be null, and, can also change between frames.
        std::shared_ptr<maple_base> vmuDevice;
        //! Most recently seen content version of the 'vmuDevice'.
        u32 reconnectVersion = 0;
        //! Read blocks cached from the underlying device.
        // Note: a map is used rather than an array because we anticipate most blocks will not be used most of the time.
        std::map<u16, std::array<u8, vmufs::BlockSize>> flashBlocks;

        static std::shared_ptr<maple_base> GetVmuDevice(int bus, int port)
        {
            return std::dynamic_pointer_cast<maple_base>(MapleDevices[bus][port]);
        }

        bool WriteBlockPhase(u16 blockID, u32 phase);
        bool CommitBlockWrite(u16 blockID);

    public:
        explicit FileSystem(int bus, int port)
            : bus(bus), port(port), vmuDevice(GetVmuDevice(bus, port)) { }

        // Prevent copying/moving.
        FileSystem(const FileSystem&) = delete;
        FileSystem& operator=(const FileSystem&) = delete;
        FileSystem(FileSystem&&) = delete;
        FileSystem& operator=(FileSystem&&) = delete;

        //! Returns nullptr on failure to read the block.
        u8* GetBlock(u16 blockID);
        VMSData GetVMSData(DirectoryEntry entry);
        DirectoryTable GetDirectoryTable();
        std::optional<FATBlock> GetFATBlock();
        std::optional<RootBlock> GetRootBlock();
        //! Indicates the vmuDevice is physically present.
        bool IsDeviceLinked();
        //! Indicates this FileSystem is ready to observe new content changes.
        // This step is required to prevent observing an inconsistent state when a remote VMU changes mid-frame
        bool CheckExternalChanges();
        //! Note: this invalidates all pointers received from associated APIs such as GetBlock.
        void ClearCachedBlocks();
        bool operator!=(FileSystem& other);
        std::string Description();

        // 'Begin()' methods work by staging the changes in the cached FileSystem blocks,
        // then returning a WriteTask which allows staggering the write messages to the target device over time.
        //
        // When a 'Begin()' method returns 'false', caller should 'CheckExternalChanges' and 'ClearCachedBlocks'.
        // Otherwise, cached blocks may be in an inconsistent state.

        //! If the entry is valid, gets a task to delete a file from the vmuDevice
        std::optional<WriteTask> BeginDelete(DirectoryEntry entry);

        //! Copies the given file to the current file system
        std::optional<WriteTask> BeginCopy(VMSData vmsData);

        //! Classify the expected outcome of the copy.
        CopyExpectation ClassifyCopy(VMSData vmsData);

        // https://github.com/OrangeFox86/Hollycast/issues/111
        // What will save look like?
        // - return a work list which has a "workUntil()..." or similar API, and a 'float progress()' API.
        // - because our cache is updated at the same time that we send any writes, the device is not treated as refreshed internally.
        // - after we are done we do fire the signal to logically reconnect the device to the DC, though.
        // - the work list can be "pumped" until enough wall clock time passes that we wish to stop.
        // - consumer approach: 'WorkUntil(allotedTime); RenderProgress();'.
        // - failure *usually* will be an upfront expression that preconditions are not met.
        // - failure mid-task could leave the card in a bad state.
        // - Need to check for sufficient space, and estimate how many writes need to be done.
        //    - Includes writes of data files, as well as moves of pre-existing data blocks to make room for game, if applicable.
    };

    // Allows staggering write operations over time in order to display progress and keep UI responsive.
    // Note: write tasks cannot be canceled, and must be driven to completion or failure.
    class WriteTask
    {
        FileSystem* fileSystem;
        std::vector<u16> blocksToWrite;
        u32 phaseCount = 0; // Number of block phases written so far.

        bool WriteOnePhase();
    public:
        static constexpr int WritePhasesPerBlock = 4;
        static constexpr int PhasesPerBlock = 5; // including the GetLastError/CompleteWrite

        WriteTask(FileSystem* fileSystem, std::vector<u16> blocksToWrite) : fileSystem(fileSystem), blocksToWrite(blocksToWrite) {}

        float Progress();
        bool IsComplete();
        bool WriteUntil(std::chrono::steady_clock::time_point deadline);
    };

    enum class FileCopyProtection : u8
    {
        NotCopyProtected = 0x80,
        CopyProtected = 0xff,
    };

    enum class FileType : u8
    {
        None = 0,
        Data = 0x33,
        Game = 0xcc,
    };

    // user region: where user visible files are stored.
    static constexpr int UserRegionSizeBlocks = 200;
    static constexpr int UserRegionLastBlockID = UserRegionSizeBlocks - 1;

    static constexpr int BlockIDSize = 2;

    static constexpr u8 DirectoryTableLastBlockID = BlocksCount - 3;
    static constexpr int DirectoryTableSizeBlocks = 13;
    static constexpr u8 DirectoryTableFirstBlockID = DirectoryTableLastBlockID - DirectoryTableSizeBlocks + 1;

    // hidden region: extra storage which is used on-demand to store user files when blocks in the user region being to malfunction.
    static constexpr int HiddenRegionSizeBlocks = BlocksCount - UserRegionSizeBlocks - DirectoryTableSizeBlocks - 1 /*root block*/ - 1 /*FAT size*/; // 41

    static constexpr u8 RootBlockID = BlocksCount - 1;
    static constexpr u8 FATBlockID = BlocksCount - 2;

    static constexpr int Magic = 0x55;

    static constexpr u16 FAT_Unallocated = 0xfffc;
    static constexpr u16 FAT_LastInFile = 0xfffa;

    // https://vmudev.net/formats.html#formats_vms_header
    // View over the 128-byte VMS header.
    class VMSHeader
    {
        u8* const data;
public:
        // Create from a pointer to VMS header data.
        VMSHeader(u8* data) : data(data) {}

        static constexpr int Size = 0x80;

        static constexpr int PaletteLengthBytes = 0x20;
        static constexpr int PaletteLength = 0x10;
        static constexpr int Offset_VMUDescription = 0;
        static constexpr int VMUDescriptionLength = 0x10;
        static constexpr int Offset_DreamcastDescription = 0x10;
        static constexpr int DreamcastDescriptionLength = 0x20;
        static constexpr int Offset_ApplicationID = 0x30;
        static constexpr int Offset_IconCount = 0x40;
        static constexpr int Offset_AnimationSpeed = 0x42;
        static constexpr int Offset_EyecatchType = 0x44;
        static constexpr int Offset_CRC = 0x46;
        static constexpr int Offset_DataBytes = 0x48;
        static constexpr int Offset_Palette = 0x60;

        std::string GetVMUDescription();
        std::string GetDreamcastDescription();
        u16 GetIconCount();
        u16 GetAnimationSpeed();

        u8* GetRawVMUDescription();
        u8* GetRawDreamcastDescription();
        u8* GetRawPalette();
        // Get palette as array of 32-bit RGBA colors.
        std::array<u32, PaletteLength> GetPalette();
    };

    // A date in binary-coded decimal (BCD).
    // BCD is 4 bits per decimal digit, so each u8 has range 0-99.
    struct BCDDate
    {
        u8 century, year, month, day, hour, minute, second;
        // 0=Mon thru 6=Sun
        u8 week_day;
    };

    // A date in binary.
    struct BinaryDate
    {
        u16 year;
        u8 month, day, hour, minute, second;
        // 0=Mon thru 6=Sun
        u8 week_day;
    };

    class DirectoryEntry
    {
        u8* data;
public:
        // Create with a pointer to the raw directory entry data.
        explicit DirectoryEntry(u8* data) : data(data) { verify(data != nullptr); }

        static constexpr int Size = 0x20; // 32

        static constexpr int Offset_FileType = 0;
        static constexpr int Offset_CopyProtection = 1;
        static constexpr int Offset_StartFAT = 2;

        static constexpr int Offset_Filename = 4;
        static constexpr int FilenameLength = 12;

        static constexpr int Offset_Date = 0x10;
        static constexpr int DateLength = 8;

        static constexpr int Offset_SizeInBlocks = 0x18;
        static constexpr int Offset_VMSHeaderBlockOffset = 0x1a;

        FileType GetFileType();
        void SetFileType(FileType value);

        std::string GetFileTypeString();

        FileCopyProtection GetFileCopyProtection();
        void SetFileCopyProtection(FileCopyProtection value);

        u16 GetStartFAT();
        void SetStartFAT(u16 value);

        u8* GetRawFilename();
        std::string GetFilename();

        BCDDate GetDate();
        void SetDate(BCDDate date);

        u16 GetSizeInBlocks();
        void SetSizeInBlocks(u16 value);

        // Note: this is generally 0 for data files, 1 for game files.
        u16 GetVMSHeaderBlockOffset();
        void SetVMSHeaderBlockOffset(u16 value);

        bool IsSameAs(DirectoryEntry& other) { return data == other.data; }
        void Clear() { memset(data, 0, Size); }
        void CopyFrom(DirectoryEntry other) { memcpy(data, other.data, Size); }

    private:
        u8* GetRawDate();
    };

    // Represents a .vmi+.vms file on disk.
    // Lazy-initializes and owns storage of the file contents.
    class VMSFile
    {
        friend VMSData;

        std::string vmsPath;

        // Note: success of the load is indicated by non-null 'fileContent'.
        // Otherwise, a non-empty 'errorMessage' is expected to be present, and 'dirEntryBuffer' may be uninitialized or empty.
        bool loadAttempted = false;
        std::unique_ptr<u8[]> fileContent;
        std::array<u8, DirectoryEntry::Size> dirEntryBuffer;
        std::string errorMessage;

        void LoadContent();

    public:

        VMSFile(std::string vmsPath) : vmsPath(vmsPath)
        {
            verify(stringEndsWith(vmsPath, ".vms"));
        }

        // Path to the .vms file.
        const std::string& VMSPath() const { return vmsPath; }
        // Filename of the .vms file. Since it is a suffix of 'VMSPath', it is known to be null terminated.
        const std::string_view VMSFilename() const;

        // Preferred public interface for accessing the vms content and directory entry.
        std::optional<VMSData> GetVMSData(std::string& outError);
    };

    // Accessor for vms file content and associated directory entry.
    // Does not own the underlying memory. User must ensure that the 'dataSource' outlives this instance.
    class VMSData
    {
        std::variant<FileSystem*, VMSFile*> dataSource;
        DirectoryEntry directoryEntry;

    public:
        VMSData(std::variant<FileSystem*, VMSFile*> dataSource, DirectoryEntry directoryEntry) : dataSource(dataSource), directoryEntry(directoryEntry) {}

        class Reader
        {
            VMSData* vmsData;
            u16 currentBlockID;

        public:
            Reader(VMSData* vmsData) : vmsData(vmsData), currentBlockID(vmsData->GetDirectoryEntry().GetStartFAT()) {}

            // If there is a next block, advances the reader to it and returns true. Otherwise, returns false.
            bool MoveNext();
            // Get pointer to current block. Can be nullptr on a failed read.
            // Valid to use if either MoveNext has not been called yet,
            // or, the most recent call to MoveNext returned true.
            u8* GetCurrentBlock();
        };

        // Gets a reader positioned on the first block of the VMS data.
        Reader GetReader() { return Reader(this); }

        DirectoryEntry GetDirectoryEntry();
        std::optional<VMSHeader> GetHeader();

        static constexpr int IconSizeBytes = 0x200; // Size of a single icon bitmap. (4 bits per pixel)
        static constexpr int IconSizePixels = IconSizeBytes * 2;
        // Write 32x32 icon to 32-bit RGBA buffer
        std::optional<std::array<u32, IconSizePixels>> ReadIconData();

        bool IsSameAs(VMSData other) { return dataSource == other.dataSource && directoryEntry.IsSameAs(other.directoryEntry); }
    };

    // View over the FAT block.
    // This is like a linked list of block IDs, packed into a single storage block.
    // We can lookup into it using a block ID, and get the ID of the next block of a file.
    class FATBlock
    {
        u8* data;
public:
        explicit FATBlock(u8* data) : data(data) { verify(data != nullptr); }
        u16 GetSuccessorBlockID(u16 blockID);
        void SetSuccessorBlockID(u16 blockID, u16 successorID);
        bool IsFree(u16 blockID);
        int CountUserFreeBlocks();
        void FreeAllBlocks(u16 startFAT);
        // Count blocks available for saving a game file
        int CountUserGameBlocks(int startingFrom = 0);
    };

    // View over the root block.
    // https://vmudev.net/filesystem.html#fs_root
    class RootBlock
    {
        u8* data;
    public:
        explicit RootBlock(u8* data) : data(data) { verify(data != nullptr); }

        // Gets the custom color if this VMU is using one.
        // Note: this is meant to interop well with ImU32 from ImGui
        std::optional<u32> GetCustomColor();
    private:
        // Get a pointer to the magic number which identifies the root block.
        u8* GetMagic();
        static constexpr int MagicLength = 0x10;
        static constexpr int Offset_UseCustomColor = MagicLength;
        static constexpr int ColorBlue = 0x11;
        static constexpr int ColorGreen = 0x12;
        static constexpr int ColorRed = 0x13;
        static constexpr int ColorAlpha = 0x14;

        static constexpr int Offset_Timestamp = 0x30;
        static constexpr int TimestampLength = 8;
        u8* GetTimestampBinary();
        u16 GetVolumeLast();
        u16 GetPartition();
        u16 GetRoot();
        u16 GetFATFirst();
        u16 GetFATSize();
        u16 GetDirLast();
        u16 GetDirSize();

        // Get the ID of a predefined icon from the Dreamcast BIOS.
        u8 GetIcon();
        void SetIcon(u8 value);

        u8 GetSort();
        u16 GetHiddenFirst();
        u16 GetHiddenSize();
        u16 GetGameFirst();
        u16 GetGameSize();
    };
    // Iterable view over a VMU's directory table.
    // Note: when iterating, caller must manually filter out entries with 'Kind == None'.
    class DirectoryTable
    {
        FileSystem* const fileSystem;
    public:
        DirectoryTable(FileSystem* fileSystem) : fileSystem(fileSystem) { }

    private:
        static constexpr int EntriesPerBlock = BlockSize / DirectoryEntry::Size;
        static constexpr int EndIndex = DirectoryTableSizeBlocks * EntriesPerBlock;

    public:
        class Iterator
        {
            FileSystem* fileSystem;
            int index;
        public:
            Iterator(FileSystem* fileSystem, int index) : fileSystem(fileSystem), index(index) { }

            std::optional<DirectoryEntry> operator*();
            u16 CurrentBlockID();
            Iterator& operator++();
            bool operator!=(Iterator& other);
            bool operator==(Iterator& other); // TODO2: we're not supposed to need this in c++20? Or is it only the other way around?
        };

        Iterator begin();
        Iterator end();

        std::vector<VMSData> GetFiles();
    };

    // This is a flags enum. Therefore it is not declared using enum class.
    enum FileMode : u16
    {
        FileMode_CopyProtected = 1,
        FileMode_Game = 2,
    };

    // https://vmudev.net/formats.html#formats_vmi
    class VMIInfo
    {
    public:
        static constexpr int Size = 0x6c; // 108
        std::array<u8, Size> data;

        static constexpr int ChecksumOffset = 0;
        static constexpr int ChecksumSize = 4;

        static constexpr int DescriptionOffset = 4;
        static constexpr int DescriptionSize = 0x20;

        static constexpr int CopyrightOffset = 0x24;
        static constexpr int CopyrightSize = 0x20;

        static constexpr int CreationTimeOffset = 0x44;
        static constexpr int CreationTimeSize = 8;

        static constexpr int VersionOffset = 0x4c;
        static constexpr int FileNumberOffset = 0x4e;

        static constexpr int VmsResourceNameOffset = 0x50;
        static constexpr int VmsResourceNameSize = 8;

        static constexpr int VmuFileNameOffset = 0x58;
        static constexpr int VmuFileNameSize = 0xc;

        static constexpr int FileModeOffset = 0x64;
        static constexpr int FileModeSize = 0x64;
        // 2 bytes after FileMode are unused/undocumented

        static constexpr int FileSizeOffset = 0x68;
        static constexpr int FileSizeSize = 4;

        static std::optional<VMIInfo> Load(std::string path);

        u32 GetChecksum();
        u8* GetRawDescription();
        std::string GetDescription();

        u8* GetRawCopyright();
        // Copyright string. Not stored in the vmu image. This is often just a description of the tool which generated the vmi file.
        std::string GetCopyright();

        u8* GetRawCreationTime();
        BinaryDate GetCreationTime();

        u16 GetVersion();
        u16 GetFileNumber();

        // Filename of the companion .VMS in the same directory.
        // Note: we ignore this and just use the vmi's filename on disk, changing extension to '.vms'.
        u8* GetRawVMSResourceName();

        u8* GetRawVMUFileName();
        std::string GetVMUFileName();

        FileMode GetFileMode();

        // Size of the companion .VMS image in bytes.
        u32 GetVMSFileSize();
    };
}
