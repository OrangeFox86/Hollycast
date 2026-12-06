#pragma once
#include "types.h"
#include <cstring>
#include <memory>

enum MapleDeviceType
{
	MDT_SegaController   =  0,
	MDT_SegaVMU          =  1,
	MDT_Microphone       =  2,
	MDT_PurupuruPack     =  3,
	MDT_AsciiStick       =  4,
	MDT_Keyboard         =  5,
	MDT_Mouse            =  6,
	MDT_LightGun         =  7,
	MDT_TwinStick        =  8,
	MDT_NaomiJamma       =  9,
	MDT_None             = 10,
	MDT_RFIDReaderWriter = 11,
	MDT_MaracasController       = 12,
	MDT_FishingController       = 13,
	MDT_PopnMusicController     = 14,
	MDT_RacingController        = 15,
	MDT_DenshaDeGoController    = 16,
	MDT_Dreameye                = 17,
	MDT_SegaControllerXL        = 18,
	MDT_DreamParaParaController = 19,
	MDT_WccfCamera				= 20,
	MDT_Count
};

enum PlainJoystickAxisId
{
	PJAI_X1 = 0,
	PJAI_Y1 = 1,
	PJAI_X2 = 2,
	PJAI_Y2 = 3,
	PJAI_X3 = 4,
	PJAI_Y3 = 5,
	PJAI_Count = 6
};

enum PlainJoystickTriggerId
{
	PJTI_L = 0,
	PJTI_R = 1,
	PJTI_L2 = 2,
	PJTI_R2 = 3,
	PJTI_Count = 4
};

enum class MaplePortType {
	user_accessible,
	built_in,
};

struct PlainJoystickState
{
	PlainJoystickState()
	{
		u32 i;
		for (i=0; i < PJAI_Count; i++)
			joy[i] = 0x80;
		for (i=0; i < PJTI_Count; i++)
			trigger[i] = 0;
	}

	u32 kcode = ~0;

	u8 joy[PJAI_Count];
	u8 trigger[PJTI_Count];
};

struct maple_device;

class MapleConfigMap
{
public:
	MapleConfigMap(maple_device* dev) : dev(dev) {}
	void SetVibration(float power, float inclination, u32 duration_ms);
	void GetInput(PlainJoystickState* pjs);
	void GetAbsCoordinates(int& x, int& y);
	void GetMouseInput(u8& buttons, int& x, int& y, int& wheel);
	void GetKeyboardInput(u8& shift, u8 keys[6]);
	void SetImage(u8 *img);
	void ResetImage();

	static void (*UpdateVibration)(u32 port, float power, float inclination, u32 duration_ms);
	bool invertMouseY = false;

private:
	u32 playerNum();

	maple_device* dev;
};

struct MapleInputState
{
	MapleInputState() : halfAxes{}, fullAxes{} {
		memset(keyboard.key, 0, sizeof(keyboard.key));
	}

	u32 kcode = ~0;
	u16 halfAxes[PJTI_Count];		// LT, RT, 2, 3
	int16_t fullAxes[PJAI_Count];	// Left X, Y, Right X, Y, Other X, Other Y
	u8 mouseButtons = ~0;
	struct {
		int x = -1;
		int y = -1;
	} absPos;
	struct {
		int16_t x = 0;
		int16_t y = 0;
		int16_t wheel = 0;
	} relPos;
	struct {
		u8 shift = 0;				// modifier keys bitmask
		u8 key[6];					// normal keys pressed
	} keyboard;
};
extern MapleInputState mapleInputState[4];

// Note: CreateDevices() should not be called after startup for arcade games.
void mcfg_CreateDevices();
void mcfg_DestroyDevice(int bus, int port);
void mcfg_DestroyDevices(bool full = true);
void mcfg_SerializeDevices(Serializer& ser);
void mcfg_DeserializeDevices(Deserializer& deser);

//! Serialize a default device state to the Serializer without installing the device
//! @param[out] ser The serializer to write to
//! @param[in] forType The device type to serialize
//! @param[in] bus The bus to serialize
//! @param[in] port The port to serialize
//! @param[in] playerNum The player number to serialize
void mcfg_SerializeDefaultDevice(Serializer& ser, MapleDeviceType forType, u32 bus, u32 port, int playerNum = -1);
//! Deserialize and discard a device from the stream
//! @param[in,out] deser The deserializer to increment the pointer of
//! @param[in] forType The device type to discard
//! @param[in] bus The bus to deserialize
//! @param[in] port The port to deserialize
//! @param[in] playerNum The player number to deserialize
void mcfg_DeserializeDiscardDevice(Deserializer& deser, MapleDeviceType forType, u32 bus, u32 port, int playerNum = -1);

constexpr int maple_getPortCount(MapleDeviceType type, MaplePortType port)
{
	switch (type)
	{
		case MDT_FishingController:
			return port == MaplePortType::user_accessible ? 0 : 1;
		case MDT_SegaController:
		case MDT_SegaControllerXL:
			return 2;
		case MDT_LightGun:
		case MDT_TwinStick:
		case MDT_AsciiStick:
		case MDT_RacingController:
			return 1;
		default:
			return 0;
	}
}

bool maple_atomiswave_coin_chute(int slot);
void push_vmu_screen(int bus_id, int bus_port, u8* buffer);
void reset_vmu_screen(int bus_id, int bus_port);
void insertRfidCard(int playerNum);
const u8 *getRfidCardData(int playerNum);
void setRfidCardData(int playerNum, u8 *data);

struct MIE;
std::shared_ptr<MIE> getMieDevice();
