/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// libcrypto's functions that Nano calls itself (NanoBiosCatalog.cpp, NanoDigest.h and its Rust), found at their first use
// (LazyLib.h). libcurl's own use of OpenSSL is libcurl's.

#include "LazyLib.h"

#ifdef NANO_LAZY_SONAME_CRYPTO

#include <string.h>

#include <openssl/evp.h>
#include <openssl/sha.h>

NANO_LAZY3(crypto, EVP_DigestFinal_ex, 0)
NANO_LAZY3(crypto, EVP_DigestInit_ex, 0)
NANO_LAZY3(crypto, EVP_DigestUpdate, 0)
NANO_LAZY1(crypto, EVP_MD_CTX_free, void())
NANO_LAZY0(crypto, EVP_MD_CTX_new, nullptr)
NANO_LAZY0(crypto, EVP_md5, nullptr)
NANO_LAZY0(crypto, EVP_sha1, nullptr)
NANO_LAZY0(crypto, EVP_sha256, nullptr)
// Callers look at the digest, not at the answer: all zeros is no file's.
NANO_LAZY3(crypto, SHA1, static_cast<unsigned char*>(a2 != nullptr ? memset(a2, 0, SHA_DIGEST_LENGTH) : nullptr))

#endif
