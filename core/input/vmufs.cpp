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
        std::string_view result(vmsPath);
        if (lastSlashPos != std::string::npos)
            result = result.substr(lastSlashPos + 1);

        // We rely on the filename being null terminated
        verify(result.data()[result.length()] == '\0');
        return result;
    }

    static std::unique_ptr<u8[]> LoadVMSContent(std::string path, u16& outSizeInBlocks, std::string& outError)
    {
        auto file = std::unique_ptr<hostfs::File>(hostfs::storage().openFile(path, "rb"));
        if (file == nullptr)
        {
            outSizeInBlocks = 0;
            outError = strprintf(i18n::T("Could not open file %s"), path.c_str());
            return nullptr;
        }

        s64 fileSize = file->size();
        // round up to nearest block. e.g. a 513-byte file would take 2 512-byte blocks.
        outSizeInBlocks = (fileSize + BlockSize - 1) / BlockSize;
        size_t bufferSize = outSizeInBlocks * BlockSize;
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

    static bool LoadDirectoryEntry(std::string vmiPath, u16 sizeInBlocks, std::array<u8, DirectoryEntry::Size>& buffer, std::string& outError)
    {
        // Note: it's not uncommon for user to have a .vms file floating around without a corresponding .vmi.
        // In the future we could consider adding functionality to cook up the necessary metadata ourselves.
        // It should probably be clear to user that this is happening if we do that.
        assert(stringEndsWith(vmiPath, ".vmi"));
        auto file = std::unique_ptr<hostfs::File>(hostfs::storage().openFile(vmiPath, "rb"));
        if (file == nullptr)
        {
            outError = strprintf(i18n::T("Could not find VMI file: %s"), vmiPath.c_str());
            return false;
        }

        if (file->size() != VMIInfo::Size)
        {
            outError = strprintf(i18n::T("VMI file is malformed: %s"), vmiPath.c_str());
            return false;
        }

        VMIInfo vmiInfo;
        if (file->read(vmiInfo.data.data(), 1, vmiInfo.data.size()) != vmiInfo.data.size())
        {
            outError = strprintf(i18n::T("Could not read VMI file: %s"), vmiPath.c_str());
            return false;
        }

        // Populate directory entry
        DirectoryEntry entryView(buffer.data());

        FileMode mode = vmiInfo.GetFileMode();
        bool isGame = mode & FileMode_Game;
        entryView.SetFileType(isGame ? FileType::Game : FileType::Data);
        entryView.SetFileCopyProtection((mode & FileMode_CopyProtected) ? FileCopyProtection::CopyProtected : FileCopyProtection::NotCopyProtected);
        entryView.SetStartFAT(0); // note: this value would be adjusted upon inserting the entry to a real file system.
        memcpy(entryView.GetRawFilename(), vmiInfo.GetRawVMUFileName(), DirectoryEntry::FilenameLength);
        entryView.SetDate(BinaryToBCD(vmiInfo.GetCreationTime()));

        // The 'VMSFileSize' field of the vmi is ignored.
        // The sizeInBlocks we found based on the actual .vms file on disk is the source of truth.
        entryView.SetSizeInBlocks(sizeInBlocks);

        // Note: if the vms doesn't match this convention, then we have no way of really knowing where its header is.
        entryView.SetVMSHeaderBlockOffset(isGame ? 1 : 0);

        return true;
    }

    void VMSFile::LoadContent()
    {
        if (this->loadAttempted)
            return;

        // Even if load fails, we will not attempt it again
        this->loadAttempted = true;

        u16 sizeInBlocks;
        std::unique_ptr<u8[]> fileContent = LoadVMSContent(vmsPath, sizeInBlocks, errorMessage);
        if (fileContent == nullptr)
            return;

        assert(stringEndsWith(vmsPath, ".vms"));
        std::string vmiPath = vmsPath;
        vmiPath.back() = ((vmiPath.back() == 'S') ? 'I' : 'i'); // cheesy way of changing the file extension to vmi
        if (!LoadDirectoryEntry(vmiPath, sizeInBlocks, dirEntryBuffer, errorMessage))
            return;

        // Both vms and vmi loaded successfully. Indicate this by storing the fileContent in a field
        this->fileContent = std::move(fileContent);
    }

    std::optional<VMSData> VMSFile::GetVMSData(std::string& outError)
    {
        LoadContent();
        outError = errorMessage;
        if (fileContent == nullptr)
            return std::nullopt;

        return VMSData(this, DirectoryEntry(dirEntryBuffer.data()));
    }
    VMSData VMSFile::GetRequiredVMSData()
    {
        verify(fileContent != nullptr);
        return VMSData(this, DirectoryEntry(dirEntryBuffer.data()));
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

        verify(std::holds_alternative<VMSFile*>(vmsData->dataSource));
        u16 nextBlockID = currentBlockID + 1;
        if (nextBlockID >= vmsData->GetDirectoryEntry().GetSizeInBlocks())
        {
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
        assert(vmsFile->loadAttempted && vmsFile->fileContent != nullptr);
        return &vmsFile->fileContent[currentBlockID * BlockSize];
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
    bool FATBlock::IsFree(u16 blockID) { return GetSuccessorBlockID(blockID) == FAT_Unallocated; }
    int FATBlock::CountUserFreeBlocks()
    {
		int count = 0;
		for (int i = 0; i < UserRegionSizeBlocks; i++)
		{
			if (IsFree(i))
				count++;
		}

		return count;
	}
    void FATBlock::FreeAllBlocks(u16 startFAT)
    {
        u16 blockID = startFAT;
        while (blockID < BlocksCount)
        {
            u16 nextBlockID = GetSuccessorBlockID(blockID);
            SetSuccessorBlockID(blockID, FAT_Unallocated);
            blockID = nextBlockID;
        }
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
    static int DmaLength(MapleMsg& msg)
    {
        // getDataSize() does not include the fixed command+dest+origin+size fields which are 4 bytes long
        return msg.getDataSize() + 4;
    }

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
        vmuDevice->RawDma((u32*)&msg, DmaLength(msg), (u32*)&rxMsg);
        // Note: we are sending the 'BlockRead' command, even if the device didn't say it has a storage function.
        // In this case, we are expecting the read to simply fail.
        if (rxMsg.command != MDRS_DataTransfer)
        {
            // Not a warning right now since this might be expected e.g. if a jump pack is used.
		    DEBUG_LOG(INPUT, "Unexpected BlockRead reply: %d", rxMsg.command);
            return nullptr;
        }

        // rxMsg starts with function code (32 bits), then block number (32 bits), then block data
        if (rxMsg.getDataSize() < BlockSize + 8)
        {
		    WARN_LOG(INPUT, "Unexpected BlockRead response size: %d", rxMsg.getDataSize());
            return nullptr;
        }

        // Insert key 'blockID' into 'flashBlocks' and get pointer to value.
        // Assumption: Inserting into map does not invalidate pointers to other map values.
        u8* block = flashBlocks[blockID].data();
        memcpy(block, &rxMsg.data[8], BlockSize);

        return block;
    }

    bool FileSystem::WriteBlockPhase(u16 blockID, u32 phase)
    {
        // Do not write if caller hasn't indicated they are ready to write to the latest version.
        if (vmuDevice == nullptr || reconnectVersion != vmuDevice->reconnect_version)
            return false;

        // Caller must ensure the block is already present and populated
        verify(blockID < vmufs::BlocksCount);
        auto blockIter = flashBlocks.find(blockID);
        verify(blockIter != flashBlocks.end());

        u8* block = blockIter->second.data();
        verify(block != nullptr);

        constexpr int phaseSize = 128;
        static_assert(phaseSize == BlockSize / WriteTask::WritePhasesPerBlock);

        MapleMsg msg{};
        msg.command = MDCF_BlockWrite;
        msg.destAP = (vmuDevice->bus_id << 6) | (1 << vmuDevice->bus_port);
        msg.originAP = (vmuDevice->bus_id << 6);
        msg.pushData(MFID_1_Storage);

        u32 blockAndPhase = blockID | phase << 16;
        msg.pushData(SWAP32(blockAndPhase));

        u32 offset = phase * phaseSize;
        u8* data = &block[offset];
        msg.pushData(data, phaseSize);

        MapleMsg rxMsg;
        vmuDevice->RawDma((u32*)&msg, DmaLength(msg), (u32*)&rxMsg);
        if (rxMsg.command != MDRS_DeviceReply)
        {
            ERROR_LOG(INPUT, "VMU write failed with code %d", rxMsg.command);
            return false;
        }

        // Mirror to internally cached block.
        // Note: caller is expected to write all 4 phases before moving on to any other operations.
        // If caller were to write only some of the phases, then a future GetBlock would simply find part of the data missing/uninitialized.
        memcpy(&flashBlocks[blockID][offset], &block[offset], phaseSize);
        return true;
    }

    bool FileSystem::CommitBlockWrite(u16 blockID)
    {
        // Example GetLastError/CompleteWrite message (hex):
		// 0d 01 00 02  00 00 00 02  00 04 00 c7
        // message 0x0d (complete write)
        // recipient: 0x01 (slot A1)
        // sender: 0x00 (console)
        // size: 0x02
        // function: storage 0x02000000
        // phase: 0x04
        // block: 0xc7 (199)
        verify(blockID < BlocksCount);

        MapleMsg msg{};
        msg.command = MDCF_GetLastError;
        msg.destAP = (vmuDevice->bus_id << 6) | (1 << vmuDevice->bus_port);
        msg.originAP = (vmuDevice->bus_id << 6);
        msg.pushData(MFID_1_Storage);

        constexpr int phase = 4;
        u32 blockAndPhase = blockID | phase << 16;
        msg.pushData(SWAP32(blockAndPhase));

        MapleMsg rxMsg;
        vmuDevice->RawDma((u32*)&msg, DmaLength(msg), (u32*)&rxMsg);
        if (rxMsg.command != MDRS_DeviceReply)
        {
            ERROR_LOG(INPUT, "VMU write failed with code %d", rxMsg.command);
            return false;
        }

        return true;
    }

    VMSData FileSystem::GetVMSData(DirectoryEntry entry)
    {
        return VMSData(this, entry);
    }

    DirectoryTable FileSystem::GetDirectoryTable() { return DirectoryTable(this); }
    std::optional<FATBlock> FileSystem::GetFATBlock()
    {
        u8* block = GetBlock(FATBlockID);
        if (block == nullptr)
        {
            WARN_LOG(INPUT, "%s: Failed to read FAT block", Description().c_str());
            return std::nullopt;
        }

        return FATBlock(block);
    }

    std::optional<RootBlock> FileSystem::GetRootBlock()
    {
        u8* block = GetBlock(RootBlockID);
        if (block == nullptr)
        {
            WARN_LOG(INPUT, "%s: Failed to read FAT block", Description().c_str());
            return std::nullopt;
        }

        return RootBlock(block);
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

    std::optional<WriteTask> FileSystem::BeginDelete(DirectoryEntry entry)
    {
        // Deletion involves the following steps:
        // - Mark the file's FAT blocks as available.
        // - Clear the directory entry.
        // Only the FAT block and containing block of the directory entry need to be written as part of this

        u16 directoryBlockID = 0xffff;
        DirectoryTable table = GetDirectoryTable();
        for (auto tableIter = table.begin(), end = table.end(); tableIter != end; ++tableIter)
        {
            auto existingEntry = *tableIter;
            if (existingEntry.has_value() && entry.IsSameAs(*existingEntry))
            {
                directoryBlockID = tableIter.CurrentBlockID();
                break;
            }
        }

        if (directoryBlockID == 0xffff)
        {
            ERROR_LOG(INPUT, "VMU device does not contain entry %s", entry.GetFilename().c_str());
            return std::nullopt;
        }

        if (entry.GetFileType() == FileType::None)
        {
            ERROR_LOG(INPUT, "Entry %s is invalid", entry.GetFilename().c_str());
            return std::nullopt;
        }

        auto fatBlock = GetFATBlock();
        if (!fatBlock.has_value())
            return std::nullopt;

        fatBlock->FreeAllBlocks(entry.GetStartFAT());
        entry.Clear();

        return WriteTask(this, { FATBlockID, directoryBlockID });
    }

    // Move data blocks in 'fileSystem' as needed to allow writing
    // a game of size 'requiredSize' contiguously to the start of the volume.
    // The volume must already have enough free space prior to calling.
    bool FileSystem::DefragmentGameRegion(u16 requiredSize, std::vector<u16>& blocksToWrite)
    {
        auto fatBlock = GetFATBlock();
        if (!fatBlock.has_value())
            return false;

        assert(fatBlock->CountUserFreeBlocks() >= requiredSize);
        auto table = GetDirectoryTable();
        auto end = table.end();
        for (int i = 0; i < requiredSize; i++)
        {
            const u16 successor = fatBlock->GetSuccessorBlockID(i);
            if (successor == FAT_Unallocated)
                continue; // 'i' is free

            const u16 source = i;

            // 'source' needs to be available for a game we are saving. Move it out of the way.
            // - Find an available 'dest' block.
            // - Find the predecessor block, or directory entry, which points to 'source'. Change it to point to 'dest'.
            // - Make 'dest' point to the successor of 'source'. Mark 'source' as free.
            // - Move the data from 'source' to 'dest'.
            u16 dest = 0xffff;
            for (int j = UserRegionLastBlockID - 1; j >= 0; j--)
            {
                if (fatBlock->IsFree(j))
                {
                    dest = j;
                    break;
                }
            }
            verify(dest < BlocksCount); // We already checked that the volume has enough space

            // Find predecessor of 'source'
            u16 predecessorBlockID = 0xffff;
            for (int j = UserRegionLastBlockID - 1; j >= 0; j--)
            {
                if (fatBlock->GetSuccessorBlockID(j) != source)
                    continue;

                predecessorBlockID = j;
                break;
            }

            if (predecessorBlockID == 0xffff)
            {
                // No predecessor found in the FAT. Find and modify the directory block which has this as its StartFAT.
                auto tableIter = table.begin();
                for (; tableIter != end; ++tableIter)
                {
                    if (!(*tableIter).has_value())
                        return false; // I/O error

                    if ((*tableIter)->GetStartFAT() == source)
                        break;
                }
                if (tableIter == end)
                {
                    // Nothing anywhere points to 'source'.
                    ERROR_LOG(INPUT, "VMU %s copy failed. File system is malformed.", Description().c_str());
                    return false;
                }

                (*tableIter)->SetStartFAT(dest);
                u16 destEntryBlockID = tableIter.CurrentBlockID();
                // We also need to write the directory block we are modifying
                if (std::find(blocksToWrite.begin(), blocksToWrite.end(), destEntryBlockID) == blocksToWrite.end())
                    blocksToWrite.push_back(destEntryBlockID);
            }
            else
            {
                fatBlock->SetSuccessorBlockID(predecessorBlockID, dest);
            }

            // Move data from 'i' to 'dest'.
            u8* data = GetBlock(i);
            if (data == nullptr)
            {
                ERROR_LOG(INPUT, "Failed to read block");
                return false;
            }

            memcpy(flashBlocks[dest].data(), data, BlockSize);
            blocksToWrite.push_back(dest);
            // Move 'i' to 'dest' and mark 'i' as free.
            fatBlock->SetSuccessorBlockID(dest, successor);
            fatBlock->SetSuccessorBlockID(i, FAT_Unallocated);
        }

        return true;
    }

    // Copy a file which already exists on the destination with the same length.
    // This allows us to skip writing the FAT block, and possibly skip writing some data blocks
    static std::optional<WriteTask> BeginCopyPreExistingSameLength(FileSystem* fileSystem, DirectoryTable::Iterator existingEntryIter, VMSData vmsData)
    {
        std::optional<FATBlock> fatBlock = fileSystem->GetFATBlock();
        if (!fatBlock.has_value())
            return std::nullopt;

        VMSData::Reader reader = vmsData.GetReader();
        std::vector<u16> blocks { existingEntryIter.CurrentBlockID() };
        DirectoryEntry entry = (*existingEntryIter).value();

        // Replace existing entry data with new entry, except keep StartFAT unchanged
        u16 startFAT = entry.GetStartFAT();
        entry.CopyFrom(vmsData.GetDirectoryEntry());
        entry.SetStartFAT(startFAT);

        // Copy changed blocks from vmsData to current file system
        u16 blockID = startFAT;
        while (true)
        {
            u8* existingData = fileSystem->GetBlock(blockID);
            if (existingData == nullptr)
                return std::nullopt;

            u8* newData = reader.GetCurrentBlock();
            if (newData == nullptr)
                return std::nullopt;

            if (memcmp(existingData, newData, BlockSize) != 0)
            {
                // We speculate that copying over a pre-existing file of the same length is likely to have some unchanged blocks between the old and new versions
                // Writing is about 5x slower than reading on VMU hardware, so, if we can read to avoid writing more than say 20% of the time, we come out ahead versus writing without ever reading
                memcpy(existingData, newData, BlockSize);
                blocks.push_back(blockID);
            }
            else
            {
                DEBUG_LOG(INPUT, "Skipping block write %d due to data already matching", blockID);
            }

            blockID = fatBlock->GetSuccessorBlockID(blockID);
            bool destHasNext = blockID < BlockSize;
            bool sourceHasNext = reader.MoveNext();
            if (destHasNext != sourceHasNext)
            {
                // Something is not matching up, either the source or dest is not the size it claimed to be.
                ERROR_LOG(INPUT, "Copy failed! VMU %s image may be malformed", fileSystem->Description().c_str());
                return std::nullopt;
            }

            if (!destHasNext)
                break;
        }

        return WriteTask(fileSystem, std::move(blocks));
    }

    std::optional<WriteTask> FileSystem::BeginCopy(VMSData vmsData)
    {
        auto classification = ClassifyCopy(vmsData);
        if (classification != CopyDecision::Valid && classification != CopyDecision::WillOverwrite)
        {
            ERROR_LOG(INPUT, "VMU %s copy failed (error code %d).", Description().c_str(), (int)classification);
            return std::nullopt;
        }

        DirectoryEntry entryToCopy = vmsData.GetDirectoryEntry();
        DirectoryTable table = GetDirectoryTable();
        DirectoryTable::Iterator destEntryIter = table.FindEntryToOverwrite(vmsData);
        DirectoryTable::Iterator end = table.end();
        if (destEntryIter == end)
        {
            // No file present with matching name. Just use any free entry.
            for (auto tableIter = table.begin(); tableIter != end; ++tableIter)
            {
                std::optional<DirectoryEntry> candidate = *tableIter;
                if (!candidate.has_value())
                    return std::nullopt; // I/O error

                if (candidate->GetFileType() == FileType::None)
                {
                    destEntryIter = tableIter;
                    break;
                }
            }

            if (destEntryIter == end)
            {
                // This shouldn't really be possible on a well formed VMU
                ERROR_LOG(INPUT, "VMU %s copy failed. Directory table is full.", Description().c_str());
                return std::nullopt;
            }
        }
        else if ((*destEntryIter)->GetSizeInBlocks() == entryToCopy.GetSizeInBlocks())
        {
            // Special case: a file already exists with the same name and same length
            return BeginCopyPreExistingSameLength(this, destEntryIter, vmsData);
        }
        else
        {
            // File already exists under this name but with a different length.
            // Handle it by freeing its blocks in the FAT. Then we will proceed as if 'destEntryIter' is a new entry.
            auto fatBlock = GetFATBlock();
            if (!fatBlock.has_value())
                return std::nullopt;

            fatBlock->FreeAllBlocks((*destEntryIter)->GetStartFAT());
        }

        auto fatBlock = GetFATBlock();
        if (!fatBlock.has_value())
            return std::nullopt;

        (*destEntryIter)->CopyFrom(entryToCopy);
        std::vector<u16> blocksToWrite{ FATBlockID, destEntryIter.CurrentBlockID() };

        if (entryToCopy.GetFileType() == FileType::Game)
        {
            // A game file must be contiguous at the start of the volume
            (*destEntryIter)->SetStartFAT(0);
            u16 size = entryToCopy.GetSizeInBlocks();
            u16 lastBlockID = size - 1;
            DefragmentGameRegion(size, blocksToWrite);

            // Setup the FAT for the game. Any blocks taking up space should be free now.
            for (int i = 0; i < lastBlockID; i++)
            {
                verify(fatBlock->IsFree(i));
                fatBlock->SetSuccessorBlockID(i, i + 1);
            }
            verify(fatBlock->IsFree(lastBlockID));
            fatBlock->SetSuccessorBlockID(lastBlockID, FAT_LastInFile);

            auto reader = vmsData.GetReader();
            for (int i = 0; i <= lastBlockID; i++)
            {
                u8* sourceBlock = reader.GetCurrentBlock();
                if (sourceBlock == nullptr)
                {
                    ERROR_LOG(INPUT, "Failed to read block");
                    return std::nullopt;
                }

                memcpy(flashBlocks[i].data(), sourceBlock, BlockSize);
                blocksToWrite.push_back(i);
                if (i != lastBlockID && !reader.MoveNext())
                {
                    ERROR_LOG(INPUT, "Failed to read block");
                    return std::nullopt;
                }
            }
        }
        else
        {
            if (entryToCopy.GetFileType() != FileType::Data)
            {
                ERROR_LOG(INPUT, "%s has unexpected file type %d", entryToCopy.GetFilename().c_str(), entryToCopy.GetFileType());
                return std::nullopt;
            }

            u16 startFAT = 0xffff;
            // Data files are generally written from the end toward the start (tends to leave more space for a game)
            for (int i = UserRegionLastBlockID - 1; i >= 0; i--)
            {
                if (fatBlock->IsFree(i))
                {
                    startFAT = i;
                    break;
                }
            }
            verify(startFAT < BlocksCount);
            (*destEntryIter)->SetStartFAT(startFAT);

            auto reader = vmsData.GetReader();
            u16 blockID = startFAT;
            while (true)
            {
                u8* sourceBlock = reader.GetCurrentBlock();
                if (sourceBlock == nullptr) // TODO2: nulls coming out these should log error internally
                    return std::nullopt;

                memcpy(flashBlocks[blockID].data(), sourceBlock, BlockSize);
                blocksToWrite.push_back(blockID);

                if (!reader.MoveNext())
                {
                    // No more blocks. Finalize.
                    fatBlock->SetSuccessorBlockID(blockID, FAT_LastInFile);
                    break;
                }

                // Find next block. Link current block to next.
                u16 nextBlockID = 0xffff;
                for (int i = blockID - 1; i >= 0; i--)
                {
                    if (fatBlock->IsFree(i))
                    {
                        nextBlockID = i;
                        break;
                    }
                }
                verify(nextBlockID < BlocksCount);
                fatBlock->SetSuccessorBlockID(blockID, nextBlockID);
                blockID = nextBlockID;
            }
        }

        return WriteTask(this, std::move(blocksToWrite));
    }

    CopyDecision FileSystem::ClassifyCopy(VMSData vmsData)
    {
        auto table = GetDirectoryTable();
        auto end = table.end();
        auto existingEntry = table.FindEntryToOverwrite(vmsData);
        if (existingEntry != end)
        {
            // Overwrite file case.

            if (!(*existingEntry).has_value())
                return CopyDecision::IOError;

            // Note: changing the file type between data and game has various sharp corners.
            // Such as needing to actually move the file blocks to start of image, or, needing to overwrite both a same-named data file
            // and a game file on the destination image. Since these kinds of changes are very rare, we just won't support it for now.
            if ((*existingEntry)->GetFileType() != vmsData.GetDirectoryEntry().GetFileType())
                return CopyDecision::NotSupported;

            auto oldSize = (*existingEntry)->GetSizeInBlocks();
            auto newSize = vmsData.GetDirectoryEntry().GetSizeInBlocks();
            auto sizeDelta = newSize - oldSize;
            if (sizeDelta > 0)
            {
                auto fatBlock = GetFATBlock();
                if (!fatBlock.has_value())
                    return CopyDecision::IOError;

                if (fatBlock->CountUserFreeBlocks() < sizeDelta)
                    return CopyDecision::InsufficientSpace;
            }

            return CopyDecision::WillOverwrite;
        }

        // New file case.
        auto fatBlock = GetFATBlock();
        if (!fatBlock.has_value())
            return CopyDecision::IOError;

        if (fatBlock->CountUserFreeBlocks() < vmsData.GetDirectoryEntry().GetSizeInBlocks())
            return CopyDecision::InsufficientSpace;

        return CopyDecision::Valid;
    }
    // end class FileSystem

    // begin class WriteTask
    float WriteTask::Progress()
    {
        return (float)phaseCount / (blocksToWrite.size() * PhasesPerBlock);
    }

    bool WriteTask::IsComplete()
    {
        return phaseCount == (blocksToWrite.size() * PhasesPerBlock);
    }

    bool WriteTask::WriteOnePhase()
    {
        assert(!IsComplete());

        u16 currentBlockID = this->blocksToWrite[phaseCount / PhasesPerBlock];
        u32 currentPhase = phaseCount % PhasesPerBlock;
        phaseCount++;

        bool result = currentPhase == 4
            ? fileSystem->CommitBlockWrite(currentBlockID)
            : fileSystem->WriteBlockPhase(currentBlockID, currentPhase);

        if (!result || IsComplete())
        {
            fileSystem->vmuDevice->requestReconnect();
        }

        return result;
    }

    bool WriteTask::WriteUntil(std::chrono::steady_clock::time_point deadline)
    {
        while (!IsComplete() && std::chrono::steady_clock::now() < deadline)
        {
            if (!WriteOnePhase())
                return false;
        }

        return true;
    }
    // end class WriteTask

    // begin class DirectoryTable::Iterator
    u16 DirectoryTable::Iterator::CurrentBlockID()
    {
        int blockOffset = index / EntriesPerBlock;
        int blockID = DirectoryTableLastBlockID - blockOffset;
        return blockID;
    }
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
        int blockID = CurrentBlockID();
        u8* block = fileSystem->GetBlock(blockID);
        if (block == nullptr)
        {
            WARN_LOG(INPUT, "%s: Failed to read directory", fileSystem->Description().c_str());
            return std::nullopt;
        }

        int entryID = index % EntriesPerBlock;
        int entryOffset = entryID * DirectoryEntry::Size;
        return DirectoryEntry(&block[entryOffset]);
    }

    DirectoryTable::Iterator& DirectoryTable::Iterator::operator++()
    {
        index++;
        return *this;
    }

    bool DirectoryTable::Iterator::operator==(Iterator& other)
    {
        return fileSystem == other.fileSystem && index == other.index;
    }

    bool DirectoryTable::Iterator::operator!=(Iterator& other)
    {
        return !(*this == other);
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

    DirectoryTable::Iterator DirectoryTable::FindEntryToOverwrite(VMSData vmsData)
    {
        DirectoryEntry entryToCopy = vmsData.GetDirectoryEntry();
        u8* rawFilename = entryToCopy.GetRawFilename();
        bool entryIsGame = entryToCopy.GetFileType() == FileType::Game;

        auto endIter = end();
        // First match a file with the same filename
        for (auto tableIter = begin(); tableIter != endIter && (*tableIter).has_value(); ++tableIter)
        {
            if (memcmp((*tableIter)->GetRawFilename(), rawFilename, DirectoryEntry::FilenameLength) == 0)
            {
                return tableIter;
            }
        }

        // No filename matched. If source is a game and dest FS already has a game, we will overwrite that
        if (entryIsGame)
        {
            for (auto tableIter = begin(); tableIter != endIter && (*tableIter).has_value(); ++tableIter)
            {
                if ((*tableIter)->GetFileType() == FileType::Game)
                    return tableIter;
            }
        }


        return endIter;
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
