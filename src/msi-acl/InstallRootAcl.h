// SPDX-License-Identifier: MIT

#ifndef SYNERGY_MSI_ACL_INSTALLROOTACL_H
#define SYNERGY_MSI_ACL_INSTALLROOTACL_H

#include <windows.h>

#include <filesystem>
#include <string>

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

// Whether the install root may be written to.
//
// Walks the path from the volume root down, refusing reparse points, path
// aliases and volumes without persistent access control lists. The ancestors
// of the root belong to the volume; the root itself belongs to this product.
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
