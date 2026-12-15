// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc

// The configuration of a bb-storage for the tests of cppmcache's gRPC client: the CAS and the action
// cache in memory, open to everyone. The image is pinned in .github/workflows/ci.yml to a version
// that stores blobs whole: the later ones need chunking parameters (RepMaxCDC) in this file.
local blobstore(newBlocks) = {
  'local': {
    keyLocationMap: { inMemory: { entries: 65536 }, maximumGetAttempts: 16, maximumPutAttempts: 64 },
    oldBlocks: 8,
    currentBlocks: 24,
    newBlocks: newBlocks,
    blocksInMemory: { blockSizeBytes: 8388608 },
  },
};
local allow = { allow: {} };
{
  grpcServers: [{ listenAddresses: [':8980'], authenticationPolicy: allow }],
  maximumMessageSizeBytes: 16777216,
  contentAddressableStorage: { backend: blobstore(3), getAuthorizer: allow, putAuthorizer: allow, findMissingAuthorizer: allow },
  actionCache: { backend: blobstore(1), getAuthorizer: allow, putAuthorizer: allow },
  executeAuthorizer: allow,
}
