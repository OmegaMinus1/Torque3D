//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#ifndef _TORQUE_CRYPTO_ANTICHEATSESSION_H_
#define _TORQUE_CRYPTO_ANTICHEATSESSION_H_

#ifndef _TORQUE_TYPES_H_
#include "platform/types.h"
#endif

//-----------------------------------------------------------------------------
// Public anti-cheat transport interface (ANTICHEAT_TRANSPORT_SPEC.md).
//
// This is the ONLY anti-cheat header the engine includes. It is deliberately
// free of any crypto type or implementation detail: no libsodium, no key
// schedule, no key material, no wire-format structs. The per-connection crypto
// state lives entirely behind AntiCheat::Session (a PIMPL), so the engine links
// against a prebuilt anti-cheat library through this interface and never sees
// the implementation source.
//
// The engine drives the session at the four connect hooks (the handshake) and
// on the established packet path (seal/open). All data crosses this boundary as
// raw bytes and small scalars; the session owns the keys, counters, directions,
// replay window and padding policy internally.
//-----------------------------------------------------------------------------

namespace AntiCheat
{
   /// Byte lengths the engine needs to size buffers and bit counts on the wire.
   /// These mirror the internal crypto constants; the implementation
   /// static_asserts that they still match, so a drift is a build error, not a
   /// silent protocol break.
   static const U32 EphemeralPublicBytes = 32;   ///< X25519 public key
   static const U32 SignatureBytes       = 64;   ///< Ed25519 signature
   static const U32 PacketOverheadBytes  = 41;   ///< max bytes seal() adds to a packet

   /// Outcome of reading a handshake message. The engine maps these to its
   /// connection error strings (CHR_BUILD / CHR_SIG / CHR_CRYPTO).
   enum HandshakeResult
   {
      Handshake_OK = 0,        ///< verified; session keys derived
      Handshake_BadBuild,      ///< build id mismatch
      Handshake_BadSignature,  ///< server identity signature failed (client side)
      Handshake_Failed         ///< key derivation failed
   };

   /// Opaque per-connection crypto state. Create one per NetConnection; destroy
   /// it with destroy(). All methods are no-ops / return failure until the
   /// handshake has derived keys.
   class Session
   {
   public:
      static Session* create();
      void destroy();

      // --- handshake: client side ---

      /// Mark this session as the client and copy our ephemeral public key out
      /// (for ConnectRequest). @a outEphPub must hold EphemeralPublicBytes.
      void beginClient(U8* outEphPub);

      /// The build id this side advertises on the wire.
      U32 buildId() const;

      /// Read the server's ConnectAccept: check the build id, verify the
      /// signature over the transcript against the pinned server key, then
      /// derive session keys. @a serverEphPub is EphemeralPublicBytes; @a sig is
      /// @a sigLen bytes (expected SignatureBytes).
      HandshakeResult readServerAccept(const U8* serverEphPub, U32 buildId,
                                       U32 sequence, const U8* sig, U32 sigLen);

      // --- handshake: server side ---

      /// Read the client's ConnectRequest: check the build id, make our own
      /// ephemeral key, derive session keys. Marks this session as the server.
      /// @a clientEphPub is EphemeralPublicBytes.
      HandshakeResult readClientRequest(const U8* clientEphPub, U32 buildId,
                                        U32 sequence);

      /// Produce our ConnectAccept fields: ephemeral public key
      /// (EphemeralPublicBytes), build id, and the signature over the transcript
      /// (SignatureBytes). Valid only after readClientRequest succeeded.
      void writeServerAccept(U8* outEphPub, U32* outBuildId, U8* outSig);

      // --- established packet path ---

      /// True once session keys are derived and seal/open are live.
      bool isReady() const;

      /// Server policy: pad sealed packets up to a size boundary (size-analysis
      /// defense). Off by default.
      void setPadding(bool on);

      /// Seal a plaintext packet [in, inLen] into [out, outCap].
      /// @return the on-wire length, or 0 on failure (e.g. over the MTU budget).
      U32 seal(const U8* in, U32 inLen, U8* out, U32 outCap);

      /// Open an on-wire packet [in, inLen] into [out, outCap].
      /// @return the plaintext length, or 0 to drop (tamper / replay / bad key).
      U32 open(const U8* in, U32 inLen, U8* out, U32 outCap);

   private:
      struct Impl;
      Impl* mImpl;
      Session();
      ~Session();
      Session(const Session&);
      Session& operator=(const Session&);
   };

} // namespace AntiCheat

#endif // _TORQUE_CRYPTO_ANTICHEATSESSION_H_
