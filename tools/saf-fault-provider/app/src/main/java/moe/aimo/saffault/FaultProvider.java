package moe.aimo.saffault;

import android.content.SharedPreferences;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import android.util.Log;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;

/* A Storage Access Framework provider that injects one named fault into the
 * operations AngelSound uses.  Everything else behaves like a normal folder
 * backed by a private directory, so a test can switch one failure on at a
 * time and check the app does not fake success, lose a take, or crash.
 *
 * Faults (set via ControlActivity, see the manifest):
 *   none          normal behaviour (control run)
 *   create_null   createDocument returns null (provider refuses new files)
 *   write_short   the output stream accepts a few bytes then fails
 *   write_throw   opening the output stream throws
 *   delete_throw  deleteDocument throws
 *   list_throw    queryChildDocuments throws
 *   read_throw    openDocument for reading throws
 */
public class FaultProvider extends DocumentsProvider {
    static final String TAG = "SafFault";
    static final String ROOT_ID = "saffault-root";
    static final String AUTHORITY = "moe.aimo.saffault.documents";

    private static final String[] DEFAULT_ROOT_PROJECTION = {
            Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_TITLE,
            Root.COLUMN_FLAGS, Root.COLUMN_MIME_TYPES,
    };
    private static final String[] DEFAULT_DOC_PROJECTION = {
            Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE,
            Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS,
    };

    private File baseDir() {
        File dir = new File(getContext().getFilesDir(), "folder");
        if (!dir.exists()) {
            dir.mkdirs();
        }
        return dir;
    }

    private String fault() {
        SharedPreferences p = getContext().getSharedPreferences(
                ControlActivity.PREFS, 0);
        return p.getString(ControlActivity.KEY_FAULT, "none");
    }

    private boolean faultIs(String name) {
        return name.equals(fault());
    }

    private File fileFor(String documentId) {
        String child = documentId.startsWith(ROOT_ID + "/")
                ? documentId.substring(ROOT_ID.length() + 1) : "";
        return child.isEmpty() ? baseDir() : new File(baseDir(), child);
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Cursor queryRoots(String[] projection) {
        MatrixCursor cursor = new MatrixCursor(
                projection != null ? projection : DEFAULT_ROOT_PROJECTION);
        MatrixCursor.RowBuilder row = cursor.newRow();
        row.add(Root.COLUMN_ROOT_ID, ROOT_ID);
        row.add(Root.COLUMN_DOCUMENT_ID, ROOT_ID);
        row.add(Root.COLUMN_TITLE, "SAF Faults");
        row.add(Root.COLUMN_FLAGS,
                Root.FLAG_SUPPORTS_CREATE | Root.FLAG_SUPPORTS_IS_CHILD);
        row.add(Root.COLUMN_MIME_TYPES, "*/*");
        return cursor;
    }

    @Override
    public Cursor queryDocument(String documentId, String[] projection)
            throws FileNotFoundException {
        MatrixCursor cursor = new MatrixCursor(
                projection != null ? projection : DEFAULT_DOC_PROJECTION);
        includeFile(cursor, documentId);
        return cursor;
    }

    @Override
    public Cursor queryChildDocuments(String parentDocumentId, String[] projection,
                                      String sortOrder) throws FileNotFoundException {
        if (faultIs("list_throw")) {
            throw new FileNotFoundException("injected list_throw");
        }
        MatrixCursor cursor = new MatrixCursor(
                projection != null ? projection : DEFAULT_DOC_PROJECTION);
        File dir = fileFor(parentDocumentId);
        File[] children = dir.listFiles();
        if (children != null) {
            for (File child : children) {
                includeFile(cursor, ROOT_ID + "/" + child.getName());
            }
        }
        return cursor;
    }

    private void includeFile(MatrixCursor cursor, String documentId) {
        File file = fileFor(documentId);
        MatrixCursor.RowBuilder row = cursor.newRow();
        row.add(Document.COLUMN_DOCUMENT_ID, documentId);
        row.add(Document.COLUMN_DISPLAY_NAME, file.getName());
        row.add(Document.COLUMN_MIME_TYPE,
                file.isDirectory() ? Document.MIME_TYPE_DIR : "audio/wav");
        row.add(Document.COLUMN_SIZE, file.length());
        row.add(Document.COLUMN_LAST_MODIFIED, file.lastModified());
        row.add(Document.COLUMN_FLAGS, Document.FLAG_SUPPORTS_DELETE);
    }

    @Override
    public String createDocument(String parentDocumentId, String mimeType,
                                 String displayName) throws FileNotFoundException {
        if (faultIs("create_null")) {
            Log.w(TAG, "createDocument -> null (injected)");
            return null;
        }
        File file = new File(fileFor(parentDocumentId), displayName);
        try {
            if (Document.MIME_TYPE_DIR.equals(mimeType)) {
                if (!file.mkdir()) {
                    throw new FileNotFoundException("cannot create dir");
                }
            } else if (!file.createNewFile()) {
                throw new FileNotFoundException("cannot create file");
            }
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
        return ROOT_ID + "/" + displayName;
    }

    @Override
    public void deleteDocument(String documentId) throws FileNotFoundException {
        if (faultIs("delete_throw")) {
            throw new FileNotFoundException("injected delete_throw");
        }
        File file = fileFor(documentId);
        if (!file.delete()) {
            throw new FileNotFoundException("cannot delete " + documentId);
        }
    }

    @Override
    public ParcelFileDescriptor openDocument(String documentId, String mode,
                                             CancellationSignal signal)
            throws FileNotFoundException {
        boolean write = mode.contains("w") || mode.contains("a");
        if (!write && faultIs("read_throw")) {
            throw new FileNotFoundException("injected read_throw");
        }
        File file = fileFor(documentId);
        if (faultIs("write_throw") && write) {
            throw new FileNotFoundException("injected write_throw");
        }
        if (faultIs("write_short") && write) {
            return shortWriteDescriptor(file);
        }
        return ParcelFileDescriptor.open(file,
                write ? ParcelFileDescriptor.MODE_WRITE_ONLY
                      : ParcelFileDescriptor.MODE_READ_ONLY);
    }

    /* A descriptor backed by a pipe that emits a few bytes then closes, so the
     * writer's flush/close sees a truncated file - the "short write" fault. */
    private ParcelFileDescriptor shortWriteDescriptor(File target)
            throws FileNotFoundException {
        try {
            final ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
            final ParcelFileDescriptor readEnd = pipe[0];
            final ParcelFileDescriptor writeEnd = pipe[1];
            Thread pump = new Thread(() -> {
                try (FileOutputStream ignored = new FileOutputStream(target)) {
                    /* Emit a partial file then stop, mimicking a storage that
                     * accepted some bytes and then failed. */
                    ignored.write(new byte[] { 'R', 'I', 'F', 'F' });
                    ignored.flush();
                } catch (IOException e) {
                    Log.w(TAG, "short write pump failed", e);
                } finally {
                    try {
                        writeEnd.close();
                    } catch (IOException ignored) {
                    }
                }
            });
            pump.start();
            return readEnd;
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
    }

    @Override
    public boolean isChildDocument(String parentDocumentId, String documentId) {
        return documentId.startsWith(ROOT_ID);
    }

    @Override
    public String getDocumentType(String documentId) throws FileNotFoundException {
        return fileFor(documentId).isDirectory()
                ? Document.MIME_TYPE_DIR : "audio/wav";
    }
}
