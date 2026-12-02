/*
 * secure.h - device key on the ATECC608A (Lab 6 approach).
 *
 * The chip is only ever READ and asked to sign. This code never writes the
 * configuration, never locks anything and never creates a key: a chip that is
 * not provisioned is reported, not "fixed".
 */
#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <SparkFun_ATECCX08a_Arduino_Library.h>
#include <mbedtls/md.h>
#include "payload.h"

static const uint8_t ECC_I2C_ADDRESS = 0x60;
static const int ECC_SDA = 21;                       // ESP32 default I2C pins
static const int ECC_SCL = 22;

static ATECCX08A atecc;
static bool eccSigning = false;                      // true only for a locked, provisioned chip
static char devicePubKeyHex[129] = "";               // X||Y of the slot 0 key
static uint32_t sigOk = 0, sigFail = 0;

inline void initSecureElement() {
  Wire.begin(ECC_SDA, ECC_SCL);                      // 100 kHz: the chip's wake-up pulse relies on it
  if (!atecc.begin(ECC_I2C_ADDRESS, Wire, Serial)) {
    Serial.println("[ECC] ATECC608A not found at 0x60 (check SDA D21, SCL D22, 3V3, GND). Records will be unsigned.");
    return;
  }
  if (!atecc.readConfigZone(false)) {                // a read: it changes nothing
    Serial.println("[ECC] Could not read the configuration zone. Records will be unsigned.");
    return;
  }

  char sn[2 * SERIAL_NUMBER_SIZE + 1];
  toHex(atecc.serialNumber, SERIAL_NUMBER_SIZE, sn);
  Serial.printf("[ECC] ATECC608A serial %s\n", sn);
  Serial.printf("[ECC]   config zone locked: %s\n", atecc.configLockStatus ? "yes" : "no");
  Serial.printf("[ECC]   data/OTP locked   : %s\n", atecc.dataOTPLockStatus ? "yes" : "no");
  Serial.printf("[ECC]   slot 0 locked     : %s\n", atecc.slot0LockStatus ? "yes" : "no");
  if (!atecc.configLockStatus || !atecc.dataOTPLockStatus) {
    Serial.println("[ECC] ATECC608A NOT PROVISIONED - ask a TA (do not lock it yourself)");
    return;
  }

  // Public half of the slot 0 key, computed in the chip; the private key never leaves it
  if (!atecc.generatePublicKey(0, false)) {
    Serial.println("[ECC] Could not read the public key. Records will be unsigned.");
    return;
  }
  toHex(atecc.publicKey64Bytes, 64, devicePubKeyHex);
  eccSigning = true;
  Serial.printf("[ECC] Signing with slot 0. Public key (X||Y): %s\n", devicePubKeyHex);
}

// Signs the exact bytes of text with the chip. sigHex needs 129 characters.
// Call from one task only (the network task): the chip's I2C bus is not shared.
inline bool signText(const char *text, char *sigHex) {
  uint8_t digest[32];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                 (const unsigned char *)text, strlen(text), digest) != 0) return false;
  if (!atecc.createSignature(digest, 0)) return false;   // r||s, 64 bytes
  toHex(atecc.signature, 64, sigHex);
  return true;
}
