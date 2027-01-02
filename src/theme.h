#ifndef THEME_H
#define THEME_H

/// @brief The colour schemes of the interface, in the order of the Settings list; config.json stores the number.
enum ColorScheme { SCHEME_DARK, SCHEME_LIGHT, SCHEME_MIDTONE, SCHEME_COUNT };

/**
 * @brief Gives the whole interface the colours of a scheme, open windows included.
 * @param scheme a ColorScheme below SCHEME_COUNT.
 */
void ApplyColorScheme(int scheme);

#endif // THEME_H
