# bedit

`bedit` is Bishop's text editor. It runs in the terminal, on the console as on the desktop, and is one small program
(`system/cmd/bedit.c`) that needs nothing but the C library. The keys you need are always written at the bottom of the screen.

    bedit notes.txt        opens the file, or starts it if it does not exist
    bedit                  starts an empty text; the name is asked when you save
    doas bedit /etc/hosts  opens a file of the system

On the desktop, a double click on a text file opens it in `bedit`.

## Keys

`^O` means Ctrl and O together.

| Key | Action |
|---|---|
| `^O` | Save; the name can be changed first, Enter confirms it |
| `^X` | Leave; asks first when something was changed |
| `^G` | Help |
| `^W` | Search; Enter alone looks for the same text again |
| `^_` | Go to a line number |
| `^C` | Show the line, the column and how far you are in the file |
| `^K` | Cut the line; press it again to cut the next ones too |
| `^U` | Paste the lines cut, above the cursor |
| `^Z` | Undo: a word, a run of deletions or a line at a time, back to the text as it was opened |
| `^R` | Redo what was undone |
| `^A`, Home | Start of the line |
| `^E`, End | End of the line |
| `^Y`, Page Up | Previous page |
| `^V`, Page Down | Next page |
| `^D`, Delete | Delete the character under the cursor |
| Arrows, `^B` `^F` `^P` `^N` | Left, right, up, down |

`^C` also closes a question without answering it.

The search starts after the cursor and goes on from the top of the file when it reaches the end. It makes a difference
between capitals and small letters.

To copy lines, cut them with `^K`, paste them back with `^U`, go where the copy must be and press `^U` again.

## Saving

The new text is written to a file beside the old one, then takes its place in one step: a power cut leaves the old file
or the new one, never half of it. The owner and the rights of the file are kept. A link, a device or a file with several
names is written in place instead.

The last line always ends with a newline.

## Limits

There are no colours and no mouse. A tab is shown as 8 columns.

`bedit` can be left out in the installer, removed with `bpk delete bedit`, and put back with `bpk install bedit`.
