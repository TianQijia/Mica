#pragma once
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <optional>

// A header is a declaration, not an identity. Track replacements and in-place
// changes independently of the content-verification state.
struct MCDocumentVersion {
    dev_t device;
    ino_t inode;
    off_t length;
    timespec modified, changed;
    static std::optional<MCDocumentVersion> read(NSURL *url) {
        struct stat st{};
        if(!url.isFileURL || !url.fileSystemRepresentation ||
           lstat(url.fileSystemRepresentation,&st)!=0 || !S_ISREG(st.st_mode))return {};
        return MCDocumentVersion{st.st_dev,st.st_ino,st.st_size,st.st_mtimespec,st.st_ctimespec};
    }
    bool operator==(const MCDocumentVersion& b) const {
        return device==b.device && inode==b.inode && length==b.length &&
            modified.tv_sec==b.modified.tv_sec && modified.tv_nsec==b.modified.tv_nsec &&
            changed.tv_sec==b.changed.tv_sec && changed.tv_nsec==b.changed.tv_nsec;
    }
};
