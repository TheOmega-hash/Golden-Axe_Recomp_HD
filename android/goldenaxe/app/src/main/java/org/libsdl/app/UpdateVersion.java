package org.libsdl.app;

/** Compares numeric release components, ignoring a leading v and suffixes such as -test. */
final class UpdateVersion {
    private static int[] parts(String value) {
        if (value == null) return null;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("^[vV]?(\\d+)(?:\\.(\\d+))?(?:\\.(\\d+))?(?:[-+].*)?$").matcher(value);
        if (!m.matches()) return null;
        int[] result = new int[3];
        try { for (int i = 0; i < 3; i++) if (m.group(i + 1) != null) result[i] = Integer.parseInt(m.group(i + 1)); }
        catch (NumberFormatException e) { return null; }
        return result;
    }
    static boolean isNewer(String remote, String installed) {
        int[] a = parts(remote), b = parts(installed);
        if (a == null || b == null) return false;
        for (int i = 0; i < 3; i++) if (a[i] != b[i]) return a[i] > b[i];
        return false;
    }
}
