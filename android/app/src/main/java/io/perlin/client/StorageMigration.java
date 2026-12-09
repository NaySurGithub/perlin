package io.perlin.client;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

/** Copy before deleting; never overwrite a different destination file. */
final class StorageMigration {
    interface Progress { void update(long done, long total); }
    private StorageMigration() {}

    static void mkdir(File dir) throws IOException {
        if (!dir.isDirectory() && !dir.mkdirs())
            throw new IOException("cannot create " + dir);
    }

    private static File[] children(File dir) throws IOException {
        File[] files = dir.listFiles();
        if (files == null) throw new IOException("cannot list " + dir);
        return files;
    }

    private static long size(File file) throws IOException {
        if (Files.isSymbolicLink(file.toPath())) throw new IOException("symbolic link: " + file);
        if (!file.isDirectory()) return file.length();
        long total = 0;
        for (File child : children(file)) total += size(child);
        return total;
    }

    private static boolean equal(File a, File b) throws IOException {
        if (!a.isFile() || !b.isFile() || a.length() != b.length()) return false;
        byte[] x = new byte[65536], y = new byte[65536];
        try (FileInputStream in = new FileInputStream(a); FileInputStream other = new FileInputStream(b)) {
            int n;
            while ((n = in.read(x)) != -1) {
                int got = 0;
                while (got < n) {
                    int read = other.read(y, got, n - got);
                    if (read < 0) return false;
                    got += read;
                }
                for (int i = 0; i < n; ++i) if (x[i] != y[i]) return false;
            }
            return other.read() == -1;
        }
    }

    static void copy(File from, File to, File recovery, Progress progress) throws IOException {
        if (!from.exists()) return;
        String src = from.getCanonicalPath(), dst = to.getCanonicalPath();
        if (src.equals(dst) || dst.startsWith(src + File.separator) || src.startsWith(dst + File.separator))
            throw new IOException("overlapping migration roots");
        long total = size(from);
        copyTree(from, to, recovery, new long[] {0}, total, progress);
    }

    private static void copyTree(File from, File to, File recovery, long[] done, long total,
                                 Progress progress) throws IOException {
        if (Files.isSymbolicLink(from.toPath()) || Files.isSymbolicLink(to.toPath()))
            throw new IOException("refusing symbolic link");
        if (from.isDirectory()) {
            if (to.exists() && !to.isDirectory()) {
                copyTree(from, recovery, new File(recovery.getPath() + ".conflict"), done, total, progress);
                return;
            }
            mkdir(to);
            for (File child : children(from)) {
                if (child.getName().equals(".nomedia") || child.getName().equals(".perlin-moved-here")) continue;
                copyTree(child, new File(to, child.getName()), new File(recovery, child.getName()), done, total, progress);
            }
            return;
        }
        if (!from.isFile()) throw new IOException("not a regular file: " + from);
        File target = to;
        if (target.exists() && !equal(from, target)) {
            target = recovery;
            for (int i = 1; target.exists() && !equal(from, target); ++i)
                target = new File(recovery.getPath() + "." + i);
        }
        if (!target.exists()) {
            mkdir(target.getParentFile());
            File temporary = File.createTempFile(".perlin-migrate-", ".tmp", target.getParentFile());
            try {
                byte[] buffer = new byte[65536];
                try (FileInputStream in = new FileInputStream(from); FileOutputStream out = new FileOutputStream(temporary)) {
                    int n;
                    while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
                    out.getFD().sync();
                }
                if (!equal(from, temporary)) throw new IOException("copy verification failed: " + from);
                Files.move(temporary.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE);
                target.setLastModified(from.lastModified());
            } finally {
                temporary.delete();
            }
        }
        done[0] += from.length();
        progress.update(done[0], total);
    }

    // Only call after every source has been copied and verified.
    static boolean deleteTree(File file) {
        if (!file.exists()) return true;
        if (Files.isSymbolicLink(file.toPath())) return false;
        boolean ok = true;
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children == null) return false;
            for (File child : children)
                if (!child.getName().equals(".nomedia")) ok &= deleteTree(child);
            // Keep the media exclusion marker if a leftover file cannot be removed.
            if (!ok) return false;
            File marker = new File(file, ".nomedia");
            if (marker.exists() && !marker.delete()) return false;
        }
        return file.delete();
    }
}
