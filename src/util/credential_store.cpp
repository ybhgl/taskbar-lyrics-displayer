#include <windows.h>
#include <wincred.h>

#include "util/credential_store.h"

namespace credential_store {

bool read(const std::wstring& target, std::string& blob) {
    blob.clear();
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential) || !credential)
        return false;
    if (credential->CredentialBlob && credential->CredentialBlobSize > 0)
        blob.assign(reinterpret_cast<const char*>(credential->CredentialBlob),
                    credential->CredentialBlobSize);
    CredFree(credential);
    return !blob.empty();
}

bool write(const std::wstring& target, const std::string& blob) {
    if (blob.empty() || blob.size() > MAXDWORD)
        return false;
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.c_str());
    credential.CredentialBlobSize = static_cast<DWORD>(blob.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(blob.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&credential, 0) != FALSE;
}

void remove(const std::wstring& target) {
    CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
}

} // namespace credential_store
