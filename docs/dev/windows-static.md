# Static files on Windows

`static.c` is not built on Windows. This note lists what a port needs. Nothing here was run on Windows. Statements marked *inferred* need a test.

## Path rules

`serve()` in `static.c` splits the decoded path on `/` only, and rejects `..` and leading-dot segments. Windows accepts more forms, so on Windows these requests would escape the root, reach hidden files or devices, or give a file a second name:

| Request path | Problem |
|---|---|
| `/x%5C..%5C..%5Csecret.txt` | `\` is also a separator, so the `..` test never sees the segments |
| `/x%5C.env` | the hidden-file test misses `.env` |
| `/index.html::$DATA` | `:` selects an alternate data stream. The file is served with the wrong content type |
| `/NUL`, `/CON.txt` | device names, [reserved in every directory](https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file), with or without an extension |
| `/ENV~1` | `~` can name the 8.3 alias of a hidden file |
| `/index.html.` | trailing dots and spaces are dropped (*inferred*), so one file has several names |

Suggested check, applied to each decoded segment on Windows only. Refuse the request with 404 if a segment:

- contains `\`, `:`, `*`, `?`, `"`, `<`, `>`, `|` or a byte below 0x20;
- ends in a dot or a space;
- matches a device name, ignoring case, before its first dot;
- contains `~` followed by a digit.

This rejects some legal names, such as `a~1.js`. That is acceptable for UI assets.

As a second check, open the file, call `GetFinalPathNameByHandleW()`, and compare it with the root. This would also reject symlinks that leave the root, which spore follows today on POSIX.

## Other changes in `static.c`

- Convert the UTF-8 path to UTF-16 and use `_wopen()` and `_wstat64()`. The narrow functions use the ANSI code page.
- Open with `_O_BINARY | _O_NOINHERIT`. Without `_O_BINARY`, CRLF is translated and the byte count no longer matches `Content-Length`.
- Use `_stat64`/`_fstat64`. Plain `stat` has a 32-bit size by default.
- Replace `pread()` with one `_lseeki64()` and then `_read()`. The descriptor is private to the call.
- Build the `ETag` from `GetFileInformationByHandleEx()` and its `ChangeTime`. On Windows, `st_ctime` is the creation time, so the tag would not change after an edit.
- Define `PATH_MAX`, `S_ISDIR` and `S_ISREG`, which MSVC does not provide.

## Done when

- [ ] Every path in the table above gets 400 or 404.
