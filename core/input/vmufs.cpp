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

#include "input/vmufs.h"

#include <array>
#include <cstring>
#include <optional>
#include <variant>
#include "cfg/option.h"
#include "dreamlink/maplelink.h"
#include "hw/maple/maple_devs.h"
#include "oslib/i18n.h"
#include "oslib/oslib.h"
#include "oslib/storage.h"
#include "rend/texconv.h"
#include "stdclass.h"
#include "types.h"

namespace vmufs
{
    u16 readUInt16LittleEndian(u8* data)
    {
        return data[0] | data[1] << 8;
    }

    void writeUInt16LittleEndian(u8* data, u16 value)
    {
        data[0] = value & 0xff;
        data[1] = value >> 8 & 0xff;
    }

    u32 readUInt32LittleEndian(u8* data)
    {
        return data[0] | data[1] << 8 | data[2] << 16 | data[3] << 24;
    }

    void writeUInt32LittleEndian(u8* data, u32 value)
    {
        data[0] = value & 0xff;
        data[1] = value >> 8 & 0xff;
        data[2] = value >> 16 & 0xff;
        data[3] = value >> 24 & 0xff;
    }

    // begin class VMSFile
    const std::string_view VMSFile::VMSFilename() const
    {
        auto lastSlashPos = get_last_slash_pos(vmsPath);
        if (lastSlashPos == std::string::npos)
            return std::string_view(vmsPath);

        return std::string_view(vmsPath).substr(lastSlashPos + 1);
    }

    std::optional<VMSData> VMSFile::GetVMSData()
    {
        std::string error;
        auto entry = GetDirectoryEntry(error);
        if (entry == std::nullopt)
        {
            // TODO2: propagate out?
            WARN_LOG(INPUT, i18n::T("VMS load error: %s"), error.c_str());
            return std::nullopt;
        }

        return VMSData(this, *entry);
    }

    static std::unique_ptr<u8[]> LoadContent(std::string path, u16 sizeInBlocks, std::string& outError)
    {
        auto file = std::unique_ptr<hostfs::File>(hostfs::storage().openFile(path, "rb"));
        if (file == nullptr)
        {
            outError = strprintf(i18n::T("Could not open file %s"), path.c_str());
            return nullptr;
        }

        // TODO2: just ignore the size in the vmi file and use the vms file size as source of truth.
        // This requires propagating out the actual size we found
        s64 fileSize = file->size();
        s64 actualSizeInBlocks = (fileSize + BlockSize - 1) / BlockSize;
        if (sizeInBlocks != actualSizeInBlocks)
        {
            outError = strprintf(i18n::T("VMS file is malformed: %s"), path.c_str());
            return nullptr;
        }

        size_t bufferSize = sizeInBlocks * BlockSize;
        auto data = std::make_unique<u8[]>(bufferSize);
        if (file->read(data.get(), 1, fileSize) != fileSize)
        {
            outError = strprintf(i18n::T("Failed to read file %s"), path.c_str());
            return nullptr;
        }

        // If .vms didn't fill the whole space, then zero-fill whatever's left
        if (fileSize < bufferSize)
        {
            memset(&data[fileSize], 0, bufferSize - fileSize);
        }

        return data;
    }

    u8* VMSFile::GetContent(std::string& outError)
    {
        if (lazyFileContent == nullptr && lazyFileError.empty())
        {
            lazyFileContent = LoadContent(vmsPath, GetDirectoryEntry(outError)->GetSizeInBlocks(), lazyFileError);
        }

        outError = lazyFileError;
        return lazyFileContent.get();
    }

    static u8 BinaryToBCD(u8 value)
    {
        assert(value >= 0 && value <= 99);
        u8 digit1 = value / 10;
        u8 digit0 = value % 10;
        int digits = (digit1 << 4) | digit0;
        assert((u8)digits == digits);
        return (u8)digits;
    }

    static BCDDate BinaryToBCD(BinaryDate binaryDate)
    {
        return {
            BinaryToBCD(binaryDate.year / 100), // century
            BinaryToBCD(binaryDate.year % 100), // year
            BinaryToBCD(binaryDate.month),
            BinaryToBCD(binaryDate.day),
            BinaryToBCD(binaryDate.hour),
            BinaryToBCD(binaryDate.minute),
            BinaryToBCD(binaryDate.second),
            BinaryToBCD(binaryDate.week_day)
        };
    }

    static u8 BCDToBinary(u8 value)
    {
        // Note: this will handle invalid BCDs (nybbles > 9) by just permitting each nybble to represent up to 15 of its place-value.
        // e.g. a value `0xff` would be interpreted as (15 + 15 * 10) == 165.
        u8 lower = value & 0xf;
        u8 upper = ((value & 0xf0) >> 0x4) * 10;
        int sum = lower + upper;
        assert((u8)sum == sum);
        return (u8)sum;
    }

    static BinaryDate BCDToBinary(BCDDate bcdDate)
    {
        u16 year = (BCDToBinary(bcdDate.century) << 8) | BCDToBinary(bcdDate.year);
        return {
            year,
            BCDToBinary(bcdDate.month),
            BCDToBinary(bcdDate.day),
            BCDToBinary(bcdDate.hour),
            BCDToBinary(bcdDate.minute),
            BCDToBinary(bcdDate.second),
            BCDToBinary(bcdDate.week_day)
        };
    }

    static std::optional<std::array<u8, DirectoryEntry::Size>> LoadDirectoryEntry(std::string vmiPath, std::string& outError)
    {
        // TODO2: A corresponding .vmi file being *missing* doesn't necessarily mean something is wrong. No warning there.
        //
        // The user might have simply not put one because they don't have one.
        // It's possible to cook some of the information up and proceed without a vmi file, but it's a future goal.
        // For now we want to just stick a stub VMSData in the tree, with an associated error message available.
        assert(stringEndsWith(vmiPath, ".vmi"));
        auto file = std::unique_ptr<hostfs::File>(hostfs::storage().openFile(vmiPath, "rb"));
        if (file == nullptr)
        {
            outError = strprintf(i18n::T("Could not open file %s"), vmiPath.c_str());
            return std::nullopt;
        }

        if (file->size() != VMIInfo::Size)
        {
            outError = strprintf(i18n::T("VMI file is malformed: %s"), vmiPath.c_str());
            return std::nullopt;
        }

        VMIInfo vmiInfo;
        if (file->read(vmiInfo.data.data(), 1, vmiInfo.data.size()) != vmiInfo.data.size())
        {
            outError = strprintf(i18n::T("Failed to read file %s"), vmiPath.c_str());
            return std::nullopt;
        }

        std::array<u8, DirectoryEntry::Size> buffer;
        DirectoryEntry entryView(buffer.data());

        FileMode mode = vmiInfo.GetFileMode();
        bool isGame = mode & FileMode_Game;
        entryView.SetFileType(isGame ? FileType::Game : FileType::Data);
        entryView.SetFileCopyProtection((mode & FileMode_CopyProtected) ? FileCopyProtection::CopyProtected : FileCopyProtection::NotCopyProtected);
        entryView.SetStartFAT(0); // note: this value would be adjusted upon inserting the entry to a real file system.
        memcpy(entryView.GetRawFilename(), vmiInfo.GetRawVMUFileName(), DirectoryEntry::FilenameLength);
        entryView.SetDate(BinaryToBCD(vmiInfo.GetCreationTime()));

        // Round up to nearest block. e.g. if size were between 513-1024 we would want to use 2 512-byte blocks for it.
        entryView.SetSizeInBlocks((vmiInfo.GetVMSFileSize() + BlockSize - 1) / BlockSize);

        // Note: if the vms doesn't match this convention, then we have no way of really knowing where its header is.
        entryView.SetVMSHeaderBlockOffset(isGame ? 1 : 0);

        return buffer;
    }

    std::optional<DirectoryEntry> VMSFile::GetDirectoryEntry(std::string &outError)
    {
        if (lazyDirEntryContent == std::nullopt && lazyDirEntryError.empty())
        {
            assert(stringEndsWith(vmsPath, ".vms"));
            std::string vmiPath = vmsPath;
            vmiPath.back() = vmiPath.back() == 'S' ? 'I' : 'i'; // cheesy way of changing the file extension to vmi
            lazyDirEntryContent = LoadDirectoryEntry(vmiPath, lazyDirEntryError);
        }

        outError = lazyDirEntryError;
        if (!lazyDirEntryContent.has_value())
            return std::nullopt;

        return DirectoryEntry(lazyDirEntryContent->data());
    }
    // end class VMSFile

    // begin class VMSData
    bool VMSData::Reader::MoveNext()
    {
        if (std::holds_alternative<FileSystem*>(vmsData->dataSource))
        {
            auto fileSystem = std::get<FileSystem*>(vmsData->dataSource);
            std::optional<FATBlock> fatBlock = fileSystem->GetFATBlock();
            if (!fatBlock.has_value())
                return false;

            u16 nextBlockID = fatBlock->GetSuccessorBlockID(currentBlockID);
            if (nextBlockID >= BlocksCount)
                return false;

            currentBlockID = nextBlockID;
            return true;
        }

        VMSFile* vmsFile = std::get<VMSFile*>(vmsData->dataSource);
        std::string error;
        std::optional<DirectoryEntry> entry = vmsFile->GetDirectoryEntry(error);
        if (!entry.has_value())
        {
            // TODO2: propagate out?
            WARN_LOG(INPUT, i18n::T("VMS load error: %s"), error.c_str());
            return false;
        }

        u16 nextBlockID = currentBlockID + 1;
        if (nextBlockID >= entry->GetSizeInBlocks())
        {
            // TODO2: propagate out?
            WARN_LOG(INPUT, i18n::T("VMS load error: %s"), error.c_str());
            return false;
        }

        currentBlockID = nextBlockID;
        return true;
    }

    u8* VMSData::Reader::GetCurrentBlock()
    {
        if (std::holds_alternative<FileSystem*>(vmsData->dataSource))
        {
            auto fileSystem = std::get<FileSystem*>(vmsData->dataSource);
            return fileSystem->GetBlock(currentBlockID);
        }

        auto vmsFile = std::get<VMSFile*>(vmsData->dataSource);
        std::string error;
        u8* content = vmsFile->GetContent(error);
        if (content == nullptr)
        {
            // TODO2: propagate out?
            WARN_LOG(INPUT, i18n::T("VMS load error: %s"), error.c_str());
            return nullptr;
        }

        return &content[currentBlockID * BlockSize];
    }

    DirectoryEntry VMSData::GetDirectoryEntry()
    {
        return directoryEntry;
    }

    std::optional<VMSHeader> VMSData::GetHeader()
    {
        std::optional<DirectoryEntry> entry = GetDirectoryEntry();
        if (entry == std::nullopt)
            return std::nullopt;

        VMSData::Reader reader = GetReader();
        for (int i = 0; i < entry->GetVMSHeaderBlockOffset(); i++)
        {
            if (!reader.MoveNext())
                return std::nullopt;
        }

        u8* block = reader.GetCurrentBlock();
        if (block == nullptr)
            return std::nullopt;

        return VMSHeader(block);
    }

	void readIconDataSegment(u32* dest, u8* sourceIconData, int length, std::array<u32, VMSHeader::PaletteLength>& palette)
	{
        // Source data is 4 bits per pixel.
        // Pixel color is obtained by looking it up in the palette.
        for (int i = 0; i < length; i++)
        {
            u8 source = sourceIconData[i];
            dest[i * 2] = palette.at(source >> 4 & 0xf);
            dest[i * 2 + 1] = palette.at(source & 0xf);
        }
	}

    std::optional<std::array<u32, VMSData::IconSizePixels>> VMSData::ReadIconData()
    {
        // https://github.com/OrangeFox86/Hollycast/issues/111
        // ICONDATA_VMS icons are not displaying properly, they need special handling.
        std::optional<VMSHeader> header = GetHeader();
        if (header == std::nullopt)
            return std::nullopt;

        verify(header->GetIconCount() >= 1);
        auto palette = header->GetPalette();

		// Source data is stored as bytes with 4 bits per pixel. Destination is one array element per pixel.
		static constexpr int firstChunkSourceSize = BlockSize - VMSHeader::Size;
		static constexpr int firstChunkDestSize = firstChunkSourceSize * 2;

        std::optional<DirectoryEntry> directoryEntry = GetDirectoryEntry();
        if (directoryEntry == std::nullopt)
            return std::nullopt;

        VMSData::Reader vmsReader = GetReader();
        for (int i = 0; i < directoryEntry->GetVMSHeaderBlockOffset(); i++)
        {
            if (!vmsReader.MoveNext())
                return std::nullopt;
        }

		// A single icon is split across multiple blocks.
		// ┌──────────────────┐
		// │ 0x0 VMS header   │
		// │ 0x80 Icon 0      │
		// │      ...         │
		// │      ...         │
		// └──────────────────┘
		// ┌──────────────────┐
		// │ 0x0  ...         │
		// │ 0x80 Icon 1      │
		// │                  │
		// │                  │
		// └──────────────────┘
        std::array<u32, IconSizePixels> dest;
		readIconDataSegment(dest.data(), &vmsReader.GetCurrentBlock()[VMSHeader::Size], firstChunkSourceSize, palette);
        if (!vmsReader.MoveNext())
            return std::nullopt;

		readIconDataSegment(&dest.at(firstChunkDestSize), vmsReader.GetCurrentBlock(), VMSHeader::Size, palette);
        return dest;
    }
    // end class VMSData

    // begin class VMSHeader
    u8* VMSHeader::GetRawVMUDescription() { return &data[Offset_VMUDescription]; }

    std::string VMSHeader::GetVMUDescription()
    {
        u8* rawVMUDescription = GetRawVMUDescription();
        int len = strnlen((const char*)rawVMUDescription, VMUDescriptionLength);
        return std::string(rawVMUDescription, &rawVMUDescription[len]);
    }

    u8* VMSHeader::GetRawDreamcastDescription() { return &data[Offset_DreamcastDescription]; }

    std::string VMSHeader::GetDreamcastDescription()
    {
        u8* rawDreamcastDescription = GetRawDreamcastDescription();
        int len = strnlen((const char*)rawDreamcastDescription, DreamcastDescriptionLength);
        return std::string(rawDreamcastDescription, &rawDreamcastDescription[len]);
    }

    u8* VMSHeader::GetRawPalette() { return &data[Offset_Palette]; }

    std::array<u32, VMSHeader::PaletteLength> VMSHeader::GetPalette()
    {
        u8* rawPalette = GetRawPalette();
        std::array<u32, PaletteLength> result;
        for (int i = 0; i < PaletteLength; i++)
        {
            u16 color4444 = readUInt16LittleEndian(&rawPalette[i * 2]);
            result[i] = Unpacker4444_32<RGBAPacker>::unpack(color4444);
        }
        return result;
    }

    u16 VMSHeader::GetIconCount() { return readUInt16LittleEndian(&data[Offset_IconCount]); }

	u16 VMSHeader::GetAnimationSpeed() { return readUInt16LittleEndian(&data[Offset_AnimationSpeed]); }
    // end class VMSHeader

    // begin class DirectoryEntry
    FileType DirectoryEntry::GetFileType() { return static_cast<FileType>(data[Offset_FileType]); }
    void DirectoryEntry::SetFileType(FileType value) { data[Offset_FileType] = static_cast<u8>(value); }
    std::string DirectoryEntry::GetFileTypeString()
    {
        switch (GetFileType())
        {
            case FileType::None: return "NONE";
            case FileType::Data: return "DATA";
            case FileType::Game: return "GAME";
            default: return "?";
        }
    }

    FileCopyProtection DirectoryEntry::GetFileCopyProtection() { return static_cast<FileCopyProtection>(data[Offset_CopyProtection]); }
    void DirectoryEntry::SetFileCopyProtection(FileCopyProtection value) { data[Offset_CopyProtection] = static_cast<u8>(value); }

    u16 DirectoryEntry::GetStartFAT() { return readUInt16LittleEndian(&data[Offset_StartFAT]); }
    void DirectoryEntry::SetStartFAT(u16 value) { writeUInt16LittleEndian(&data[Offset_StartFAT], value); }

    u8* DirectoryEntry::GetRawFilename() { return &data[Offset_Filename]; }
    std::string DirectoryEntry::GetFilename()
    {
        u8* rawFilename = GetRawFilename();
        // https://github.com/OrangeFox86/Hollycast/issues/111
        // We should probably expect the filenames and VMS header descriptions to be in Shift-JIS, and convert to UTF-8 for ImGui.
        // This isn't implemented for now. But definitely should be for good Japanese game support.
        size_t len = strnlen((const char*)rawFilename, FilenameLength);
        return std::string(rawFilename, &rawFilename[len]);
    }

    u8* DirectoryEntry::GetRawDate() { return &data[Offset_Date]; }
    BCDDate DirectoryEntry::GetDate()
    {
        // Note: this is only fine because all the fields of BCDDate are bytes (no endianness concern).
        BCDDate* datePtr = (BCDDate*)GetRawDate();
        return *datePtr;
    }

    void DirectoryEntry::SetDate(BCDDate date)
    {
        // Note: this is only fine because all the fields of BCDDate are bytes (no endianness concern).
        BCDDate* datePtr = (BCDDate*)GetRawDate();
        *datePtr = date;
    }

    u16 DirectoryEntry::GetSizeInBlocks() { return readUInt16LittleEndian(&data[Offset_SizeInBlocks]); }
    void DirectoryEntry::SetSizeInBlocks(u16 value) { writeUInt16LittleEndian(&data[Offset_SizeInBlocks], value); }

    u16 DirectoryEntry::GetVMSHeaderBlockOffset() { return readUInt16LittleEndian(&data[Offset_VMSHeaderBlockOffset]); }
    void DirectoryEntry::SetVMSHeaderBlockOffset(u16 value) { writeUInt16LittleEndian(&data[Offset_VMSHeaderBlockOffset], value); }
    // end class DirectoryEntry

    // begin class FATBlock
    u16 FATBlock::GetSuccessorBlockID(u16 blockID) { return readUInt16LittleEndian(&data[blockID * BlockIDSize]); }
    void FATBlock::SetSuccessorBlockID(u16 blockID, u16 successorID) { writeUInt16LittleEndian(&data[blockID * BlockIDSize], successorID); }
    int FATBlock::CountUserFreeBlocks()
	{
		int count = 0;
		for (int i = 0; i < UserRegionSizeBlocks; i++)
		{
			if (readUInt16LittleEndian(&data[i * 2]) == FAT_Unallocated)
				count++;
		}

		return count;
	}
    // end class FATBlock

    // begin class RootBlock
    u8* RootBlock::GetMagic() { return &data[0]; }

    std::optional<u32> RootBlock::GetCustomColor()
    {
        if (!data[Offset_UseCustomColor])
            return std::nullopt;

        return data[ColorRed] | data[ColorGreen] << 8 | data[ColorBlue] << 16 | data[ColorAlpha] << 24;
    }

    void SetCustomColor(std::optional<u32> color) { std::abort(); } // https://github.com/OrangeFox86/Hollycast/issues/111: not yet implemented

    static constexpr int Offset_Timestamp = 0x30;
    u8* RootBlock::GetTimestampBinary() { return &data[Offset_Timestamp]; }
    u16 RootBlock::GetVolumeLast() { return readUInt16LittleEndian(&data[0x40]); }
    u16 RootBlock::GetPartition() { return readUInt16LittleEndian(&data[0x42]); }
    u16 RootBlock::GetRoot() { return readUInt16LittleEndian(&data[0x44]); }
    u16 RootBlock::GetFATFirst() { return readUInt16LittleEndian(&data[0x46]); }
    u16 RootBlock::GetFATSize() { return readUInt16LittleEndian(&data[0x48]); }
    u16 RootBlock::GetDirLast() { return readUInt16LittleEndian(&data[0x4a]); }
    u16 RootBlock::GetDirSize() { return readUInt16LittleEndian(&data[0x4c]); }

    u8 RootBlock::GetIcon() { return data[0x4e]; }
    void RootBlock::SetIcon(u8 value) { data[0x4e] = value; }

    u8 RootBlock::GetSort() { return data[0x4f]; }
    u16 RootBlock::GetHiddenFirst() { return readUInt16LittleEndian(&data[0x50]); }
    u16 RootBlock::GetHiddenSize() { return readUInt16LittleEndian(&data[0x52]); }
    u16 RootBlock::GetGameFirst() { return readUInt16LittleEndian(&data[0x54]); }
    u16 RootBlock::GetGameSize() { return readUInt16LittleEndian(&data[0x56]); }
    // end class RootBlock

    // begin class FileSystem
    u8* FileSystem::GetBlock(u16 blockID)
    {
        // Do not read the block, if caller hasn't indicated they're ready to observe the new version.
        if (vmuDevice == nullptr || reconnectVersion != vmuDevice->reconnect_version)
            return nullptr;

        verify(blockID < vmufs::BlocksCount);
        auto it = flashBlocks.find(blockID);
        if (it != flashBlocks.end())
            return it->second.data();

        MapleMsg msg{};
        msg.command = MDCF_BlockRead;
        msg.destAP = (vmuDevice->bus_id << 6) | (1 << vmuDevice->bus_port);
        msg.originAP = (vmuDevice->bus_id << 6);
        msg.pushData(MFID_1_Storage);
        const u32 locationWord = (blockID & 0xFF) << 24; // (BE) partition #, phase, block #
        msg.pushData(locationWord);

        MapleMsg rxMsg;
        vmuDevice->RawDma((u32*)&msg, sizeof(msg), (u32*)&rxMsg);
        // Note: we are sending the 'BlockRead' command, even if the device didn't say it has a storage function.
        // In this case, we are expecting the read to simply fail.
        if (rxMsg.command != MDRS_DataTransfer)
            return nullptr;

        // rxMsg starts with function code (32 bits), then block number (32 bits), then block data
        if (rxMsg.getDataSize() < BlockSize + 8)
        {
		    DEBUG_LOG(INPUT, "Unexpected BlockRead response size: %d", rxMsg.getDataSize());
            return nullptr;
        }

        // Insert key 'blockID' into 'flashBlocks' and get pointer to value.
        // Assumption: Inserting into map does not invalidate pointers to other map values.
        u8* block = flashBlocks[blockID].data();
        memcpy(block, &rxMsg.data[8], BlockSize);

        return block;
    }

    VMSData FileSystem::GetVMSData(DirectoryEntry entry)
    {
        return VMSData(this, entry);
    }

    DirectoryTable FileSystem::GetDirectoryTable() { return DirectoryTable(this); }
    std::optional<FATBlock> FileSystem::GetFATBlock()
    {
        u8* block = GetBlock(FATBlockID);
        return block == nullptr ? std::nullopt : std::optional(FATBlock(block));
    }

    std::optional<RootBlock> FileSystem::GetRootBlock()
    {
        u8* block = GetBlock(RootBlockID);
        return block == nullptr ? std::nullopt : std::optional(RootBlock(block));
    }

    // Note: we would normally prefer to RawDma() here. We don't because dma'ing to query attached devices,
    // will run thru logicalLinkStatus(), which would get stuck as disconnected if the sh4 is not running.
    bool FileSystem::IsDeviceLinked() { return vmuDevice != nullptr && vmuDevice->physicalLinkStatus(); }

    bool FileSystem::CheckExternalChanges()
    {
        // The vmuDevice instance which we should use, can change from frame to frame.
        // If this happens, we want to move to using whichever the "canonical" device is.
        bool changed = false;
        std::shared_ptr<maple_base> newDevice = GetVmuDevice(bus, port);
        if (vmuDevice != newDevice)
        {
            vmuDevice = newDevice;
            changed = true;
        }

        if (vmuDevice != nullptr && reconnectVersion != vmuDevice->reconnect_version)
        {
            reconnectVersion = vmuDevice->reconnect_version;
            changed = true;
        }

        return changed;
    }

    void FileSystem::ClearCachedBlocks()
    {
        flashBlocks.clear();
    }

    bool FileSystem::operator!=(FileSystem& other) { return vmuDevice != other.vmuDevice; }

	std::string FileSystem::Description() { return vmuDevice == nullptr ? "No device" : vmuDevice->description(); }
    // end class FileSystem

    // begin class DirectoryTable::Iterator
    std::optional<DirectoryEntry> DirectoryTable::Iterator::operator*()
    {
        verify(index < EndIndex);
        // Directory blocks are visited from the end, toward the start, of the volume.
        // Entries are visited from the start, toward the end, of each block.
        // e.g. the visit order below is 'e1, e2, e3, e4, e5, e6'.
        //    ┌───────────────┐
        // b1 │ e4            │
        //    │ e5            │
        //    │ e6            │
        //    └───────────────┘
        //    ┌───────────────┐
        // b2 │ e1            │
        //    │ e2            │
        //    │ e3            │
        //    └───────────────┘
        int blockOffset = index / EntriesPerBlock;
        int blockID = DirectoryTableLastBlockID - blockOffset;
        u8* block = fileSystem->GetBlock(blockID);
        if (block == nullptr)
            return std::nullopt;

        int entryID = index % EntriesPerBlock;
        int entryOffset = entryID * DirectoryEntry::Size;
        return DirectoryEntry(&block[entryOffset]);
    }

    DirectoryTable::Iterator& DirectoryTable::Iterator::operator++()
    {
        index++;
        return *this;
    }

    bool DirectoryTable::Iterator::operator!=(Iterator& other)
    {
        return fileSystem != other.fileSystem || index != other.index;
    }
    // end class DirectoryTable::Iterator

    // begin class DirectoryTable
    DirectoryTable::Iterator DirectoryTable::begin()
    {
        return DirectoryTable::Iterator(fileSystem, 0);
    }

    DirectoryTable::Iterator DirectoryTable::end()
    {
        return DirectoryTable::Iterator(fileSystem, EndIndex);
    }

    std::vector<VMSData> DirectoryTable::GetFiles()
    {
        std::vector<VMSData> result;
        for (auto entry : *this)
        {
            if (entry == std::nullopt)
                return std::vector<VMSData>{}; // Block read failed, just bail out entirely.

            if (entry->GetFileType() != FileType::None)
                result.push_back(fileSystem->GetVMSData(*entry));
        }

        return result;
    }
    // end class DirectoryTable

    // begin class VMIInfo
    std::optional<VMIInfo> VMIInfo::Load(std::string path)
    {
        hostfs::File* file = hostfs::storage().openFile(path, "rb");
        if (file == nullptr || file->size() != Size)
            return std::nullopt;

        VMIInfo result;
        if (file->read(result.data.data(), 1, result.data.size()) != result.data.size())
            return std::nullopt;

        return result;
    }

    u32 VMIInfo::GetChecksum() { return readUInt32LittleEndian(&data[ChecksumOffset]); }

    u8* VMIInfo::GetRawDescription() { return &data[DescriptionOffset]; }
    std::string VMIInfo::GetDescription()
    {
        u8* rawDescription = GetRawDescription();
        size_t len = strnlen((const char*)rawDescription, DescriptionSize);
        return std::string(rawDescription, &rawDescription[len]);
    }

    u8* VMIInfo::GetRawCopyright() { return &data[CopyrightOffset]; }
    std::string VMIInfo::GetCopyright()
    {
        u8* rawDescription = GetRawCopyright();
        size_t len = strnlen((const char*)rawDescription, CopyrightSize);
        return std::string(rawDescription, &rawDescription[len]);
    }

    u8* VMIInfo::GetRawCreationTime() { return &data[CreationTimeOffset]; }
    BinaryDate VMIInfo::GetCreationTime()
    {
        u8* rawCreationTime = GetRawCreationTime();
        u16 year = readUInt16LittleEndian(&rawCreationTime[0]);
        return {
            year,
            rawCreationTime[2], // month
            rawCreationTime[3], // day
            rawCreationTime[4], // hour
            rawCreationTime[5], // minute
            rawCreationTime[6], // second
            rawCreationTime[7], // week_day
        };
    }

    u16 VMIInfo::GetVersion() { return readUInt16LittleEndian(&data[VersionOffset]); }
    u16 VMIInfo::GetFileNumber() { return readUInt16LittleEndian(&data[FileNumberOffset]); }

    u8* VMIInfo::GetRawVMSResourceName() { return &data[VmsResourceNameOffset]; }

    u8* VMIInfo::GetRawVMUFileName() { return &data[VmuFileNameOffset]; }
    std::string VMIInfo::GetVMUFileName()
    {
        u8* rawDescription = GetRawVMUFileName();
        size_t len = strnlen((const char*)rawDescription, VmuFileNameSize);
        return std::string(rawDescription, &rawDescription[len]);
    }

    FileMode VMIInfo::GetFileMode() { return (FileMode)readUInt16LittleEndian(&data[FileModeOffset]); }
    u32 VMIInfo::GetVMSFileSize() { return readUInt32LittleEndian(&data[FileSizeOffset]); }
    // end class VMIInfo
}
