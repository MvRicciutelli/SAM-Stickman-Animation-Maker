#ifndef CONTENTSEED_H
#define CONTENTSEED_H

#include <QString>

/**
 * @brief Copies the content a Linux package bundles (brushes, patterns, libraries, stick
 *        figures) into the user's SAM folder, once per app version.
 * @param bundled_dir the installed content root (<prefix>/share/sam/content).
 * @param user_dir the user's SAM folder (Documents/SAM).
 * @param version the running app version. It is written to user_dir/.content-version after
 *        a seed, and a folder already seeded by this version is left alone.
 * @return the number of files copied.
 *
 * On Windows the installer does this (SAM.iss); a Linux package cannot write into a user's
 * home at install time, so Widget::CreatePaths() calls this at startup instead. The rules
 * are SAM.iss's: a file the user already has is never replaced (they may have edited it),
 * except the *.txt credits and license files, which always describe the packs as shipped;
 * .gitkeep placeholders are skipped. Once per version and not every launch, so a pack the
 * user deleted stays deleted until the next upgrade, as with a reinstall on Windows.
 * A missing bundled_dir (a build run from its build folder) means nothing to do.
 */
int SeedBundledContent(const QString &bundled_dir, const QString &user_dir, const QString &version);

#endif // CONTENTSEED_H
