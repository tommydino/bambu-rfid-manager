#pragma once
#include <stddef.h>
#include <stdint.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
void bambu_derive_keys_from_uid(const uint8_t* uid, size_t uid_len, MfClassicDeviceKeys* keys);
