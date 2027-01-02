// SPDX-License-Identifier: MIT

#ifndef SYNERGY_MSI_ACL_INSTALLROOTACL_H
#define SYNERGY_MSI_ACL_INSTALLROOTACL_H

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace synergy::msi {

// How much of an access control list the install root check insists on.
//
// The two installer gates ask different questions about the same folders, so
// the policy is named after the question rather than after the caller.
enum class AccessPolicy
{
  // No ordinary principal may hold write access.
  //
  // The folder that receives this product's payload has to meet this bar: an
  // ordinary user must not be able to plant a file or swap a reparse point
  // before the installer writes. The installer creates that folder and
  // applies the component permissions to it, so this holds even when the
  // parent is writable.
  Strict,
  // An ordinary principal may hold write access only when the grant was
  // inherited from an ancestor.
  //
  // A product installed on a non-system volume sits under a "Program Files"
  // whose access control list comes from the volume root and grants
  // Authenticated Users write access. Refusing to upgrade would leave the
  // user without any way to update. The inherited grant is the volume's own
  // policy, and the installer replaces it with the component permissions a
  // few actions later. An explicit grant is refused because that is what an
  // attacker adds to make the installer write into a location they control.
  InheritedGrantsOnly,
  // The access control list is not this product's to judge. Only the owner
  // has to be trusted.
  //
  // The ancestors of an install root belong to the volume, not to this
  // product. The volume root carries an explicit list that no ancestor can
  // inherit from, so their owner is the only thing worth checking.
  OwnerOnly,
};

// Whether the principal may hold the given rights without the check failing.
bool trustedPrincipal(PSID sid);

// Whether the descriptor of the given handle grants write access only to
// trusted principals.
//
// A denied access control entry never grants anything, and an entry that only
// applies to children grants nothing on the object that carries it.
bool protectedDirectory(
    HANDLE handle, DWORD prohibited, DWORD inheritedProhibited = 0, bool forNewChild = false,
    AccessPolicy policy = AccessPolicy::Strict
);

//! Whether the access control list alone grants the listed rights only to
//! trusted principals.
/*!
Unlike protectedDirectory, this does not look at the owner. The two are
judged separately in production so a diagnosis can tell which one turned a
folder down; separating them also lets the access control list rules be
exercised without administrative rights, since a test cannot make itself the
owner of a directory.
*/
bool grantedRightsAreAcceptable(
    HANDLE handle, DWORD prohibited, DWORD inheritedProhibited = 0, bool forNewChild = false,
    AccessPolicy policy = AccessPolicy::Strict
);

// Whether the installer may write into the given handle.
//
// The handle has to name a plain directory, its owner has to be trusted, and
// no ordinary principal may hold the rights that let it replace or change
// what the installer stores.
bool protectedWriteHandle(HANDLE handle, AccessPolicy policy = AccessPolicy::Strict);

// Whether the given handle may host a directory that the installer has yet to
// create and lock down.
//
// Ancestor folders on a non-system volume commonly carry a permissive write
// grant from the volume root. Refusing those grants would make a fresh install
// on such a volume impossible. What a parent must guarantee is ownership by a
// trusted principal (an untrusted owner can rewrite the DACL at any time), a
// plain directory node, and no reparse redirection. The directory created
// beneath it is immediately given a strict DACL by prepareInstallRoot.
bool protectedParentDirectory(HANDLE handle);

// Identity of one directory node in an install root chain, read from an open
// handle. Two directories at the same path after a rename or replacement have
// different volume/index pairs, whereas renaming an ancestor does not change
// the identity of the directory the path points to.
struct NodeStamp
{
  std::wstring path;
  unsigned long volumeSerial = 0;
  unsigned long indexHigh = 0;
  unsigned long indexLow = 0;
};

// Create missing levels of the install root and immediately apply the strict,
// non-inheriting product DACL to every directory created here and to the
// install root itself, then record the identity chain.
//
// Unlike the immediate preflight check this function changes state, so it is
// intended for a deferred SYSTEM custom action inside the MSI transaction.
// Existing intermediate ancestors keep their own ACLs (only their owner and
// structure are checked). An existing leaf must have a trusted owner and, on a
// fresh install, be empty before its DACL is tightened.
bool prepareInstallRoot(const std::wstring &root, bool existingProduct, std::vector<NodeStamp> &chain);

// Re-inspect every level of the recorded chain by path and require that the
// directory now at that path has the exact same volume and file index recorded
// earlier, is not a reparse point, and resolves to itself. The leaf must still
// carry a strict DACL. If any ancestor or the root was moved aside and
// replaced, the file index differs and the check refuses the install.
bool verifyInstallRootChain(const std::vector<NodeStamp> &chain);

// Whether the install root may be written to.
//
// Walks the path from the volume root down, refusing reparse points, path
// aliases and volumes without persistent access control lists. The ancestors
// of the root belong to the volume; the root itself belongs to this product.
// Callers inside MSI run prepareInstallRoot shortly after this preflight to
// create and lock down the leaf before payload files are written.
bool safeDestination(const std::wstring &root, bool existingProduct);

// Whether the given folder is a location this product may move data into.
//
// The whole chain from the volume root down is inspected, because a reparse
// point anywhere along it could redirect the copy. The payload directories are
// inspected as well, because an attacker who can replace one of those files
// controls what the migration copies.
bool trustedInstallRoot(const std::filesystem::path &root, bool allowMissing = false);

} // namespace synergy::msi

#endif // SYNERGY_MSI_ACL_INSTALLROOTACL_H
