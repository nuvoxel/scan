#pragma once

// Public key that signs NuVoxel releases (ECDSA P-256). The private key never
// leaves the release machine. nv_update checks manifest.json.sig against it.
static const char NUVOXEL_RELEASE_PUBKEY[] = R"PEM(-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE4QFFE5OtgMdnBgkVmN/VS/e3ySve
Y5CDYlgEnOkPpzuNjoC9vM/aMTlHZmULwdwna6jTSpNfuVgzlNMTFG2MTg==
-----END PUBLIC KEY-----
)PEM";
