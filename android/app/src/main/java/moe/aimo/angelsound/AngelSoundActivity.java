package moe.aimo.angelsound;

import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.util.Log;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.ActivityResultRegistry;
import androidx.activity.result.contract.ActivityResultContract;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.core.app.ActivityOptionsCompat;
import androidx.lifecycle.Lifecycle;
import androidx.lifecycle.LifecycleRegistry;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/* Activity owns the Android lifecycle.  Native is a passive engine: it only
 * receives folder/permission/lifecycle callbacks and the SAF file operations
 * it needs for an explicit read/write/delete. */
public class AngelSoundActivity extends SDLActivity {
    private static final String TAG = "AngelSound";

    private final ActivityResultRegistry mRegistry = new ActivityResultRegistry() {
        @Override
        public <I, O> void onLaunch(int requestCode, ActivityResultContract<I, O> contract,
                                    I input, ActivityOptionsCompat options) {
            Intent intent = contract.createIntent(AngelSoundActivity.this, input);
            startActivityForResult(intent, requestCode);
        }
    };
    private ActivityResultLauncher<Uri> mFolderLauncher;

    private static final class Owner implements androidx.lifecycle.LifecycleOwner {
        private final LifecycleRegistry lifecycle = new LifecycleRegistry(this);
        Owner() { lifecycle.setCurrentState(Lifecycle.State.CREATED); }
        @Override public Lifecycle getLifecycle() { return lifecycle; }
        void moveTo(Lifecycle.State state) { lifecycle.setCurrentState(state); }
    }
    private final Owner mOwner = new Owner();
    /* Instance-scoped: a stale callback from a destroyed Activity must not
     * suppress finish() on its replacement. */
    private volatile boolean sPickerPending;
    private boolean mPickerOpen;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mFolderLauncher = mRegistry.register("saf_folder", mOwner,
                new ActivityResultContracts.OpenDocumentTree(), this::onFolderChosen);
        if (savedInstanceState != null) {
            mRegistry.onRestoreInstanceState(savedInstanceState);
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        mRegistry.onSaveInstanceState(outState);
    }

    private void onFolderChosen(Uri uri) {
        mPickerOpen = false;
        sPickerPending = false;
        if (uri == null) {
            return;
        }
        int flags = Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
        try {
            getContentResolver().takePersistableUriPermission(uri, flags);
        } catch (Exception e) {
            Log.w(TAG, "persistable permission failed", e);
        }
        String value = uri.toString();
        /* Native is the single settings writer: it validates, persists and
         * only then switches the active folder. */
        nativeSetFolder(value);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        boolean dispatched = mRegistry.dispatchResult(requestCode, resultCode, data);
        /* Some ROMs return CANCELED but still deliver a valid tree URI.  Trust
         * the payload: this is the only reliable signal on those devices. */
        if (data != null && data.getData() != null) {
            onFolderChosen(data.getData());
        } else if (!dispatched) {
            /* Cancel (or a registry callback that did not survive Activity
             * recreation): still clear the native picker gate, otherwise the
             * engine stays parked and stops reading input. */
            onFolderChosen(null);
        }
        if (!dispatched) {
            super.onActivityResult(requestCode, resultCode, data);
        }
    }

    public void pickFolder() {
        runOnUiThread(() -> {
            try {
                mPickerOpen = true;
                sPickerPending = true;
                mFolderLauncher.launch(null);
            } catch (Exception e) {
                Log.w(TAG, "folder launcher failed", e);
                mPickerOpen = false;
                sPickerPending = false;
            }
        });
    }

    @Override
    protected void onStart() {
        super.onStart();
        /* The ActivityResultRegistry only launches a registered request once
         * its lifecycle owner reaches STARTED; drive the owner from the real
         * Activity lifecycle so the SAF picker actually starts. */
        mOwner.moveTo(Lifecycle.State.STARTED);
    }

    @Override
    protected void onResume() {
        super.onResume();
        mOwner.moveTo(Lifecycle.State.RESUMED);
        /* The picker is never visible while this Activity is resumed.  Clear
         * the pending flag here as a safety net in case a ROM loses the SAF
         * result callback; otherwise finish() would stay suppressed forever. */
        sPickerPending = false;
        mPickerOpen = false;
    }

    @Override
    public void finish() {
        /* Keep the task alive while our own picker is outstanding so the
         * result can still land; a stale result from a previous instance
         * cannot reach this field because sPickerPending is per-instance.
         * QUIT is otherwise honored: no unconditional suppression. */
        if (sPickerPending && !isFinishing()) {
            Log.i(TAG, "finish() suppressed while SAF picker is pending");
            return;
        }
        super.finish();
    }

    @Override
    protected void onDestroy() {
        nativeStop();
        super.onDestroy();
    }

    private static native void nativeSetFolder(String uri);
    private static native void nativeStop();

    /* Synchronous RECORD_AUDIO check for native. SDL_RequestAndroidPermission
     * does not call back when the permission is already granted, so native
     * uses this to decide whether a fresh request is even needed. */
    public boolean isMicGranted() {
        return checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }

    private static Uri tree(String value) {
        if (value == null || value.isEmpty()) {
            return null;
        }
        try {
            return Uri.parse(value);
        } catch (Exception e) {
            return null;
        }
    }

    private static Uri childrenUri(Uri tree) {
        return DocumentsContract.buildChildDocumentsUriUsingTree(
                tree, DocumentsContract.getTreeDocumentId(tree));
    }

    /* Resolve a child document by its stable document id, or (for callers that
     * only have a display name) by display name.  Matching the id first makes
     * two takes with the same display name distinguishable: the list hands the
     * native side the document id as the stable key (A4). */
    private Uri findDocument(Uri tree, String key) {
        if (tree == null || key == null) {
            return null;
        }
        String[] projection = {
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
        };
        Cursor cursor = null;
        try {
            cursor = getContentResolver().query(childrenUri(tree), projection,
                    null, null, null);
            if (cursor == null) {
                return null;
            }
            int nameCol = cursor.getColumnIndex(DocumentsContract.Document.COLUMN_DISPLAY_NAME);
            int idCol = cursor.getColumnIndex(DocumentsContract.Document.COLUMN_DOCUMENT_ID);
            int mimeCol = cursor.getColumnIndex(DocumentsContract.Document.COLUMN_MIME_TYPE);
            while (cursor.moveToNext()) {
                String display = nameCol >= 0 ? cursor.getString(nameCol) : null;
                String mime = mimeCol >= 0 ? cursor.getString(mimeCol) : null;
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    continue;
                }
                if (idCol < 0) {
                    continue;
                }
                String id = cursor.getString(idCol);
                if (key.equals(id) || key.equals(display)) {
                    return DocumentsContract.buildDocumentUriUsingTree(tree, id);
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "findDocument failed", e);
        } finally {
            if (cursor != null) {
                cursor.close();
            }
        }
        return null;
    }

    /* Flat pairs [displayName, documentId, displayName, documentId, ...] so the
     * native side can list a take by name and address it by stable id. */
    public String[] listWavs(String uriString) {
        Uri tree = tree(uriString);
        if (tree == null) {
            return new String[0];
        }
        String[] projection = {
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
        };
        Cursor cursor = null;
        java.util.ArrayList<String> out = new java.util.ArrayList<>();
        try {
            cursor = getContentResolver().query(childrenUri(tree), projection,
                    null, null, null);
            if (cursor != null) {
                int nameCol = cursor.getColumnIndex(DocumentsContract.Document.COLUMN_DISPLAY_NAME);
                int idCol = cursor.getColumnIndex(DocumentsContract.Document.COLUMN_DOCUMENT_ID);
                int mimeCol = cursor.getColumnIndex(DocumentsContract.Document.COLUMN_MIME_TYPE);
                while (cursor.moveToNext()) {
                    String display = nameCol >= 0 ? cursor.getString(nameCol) : null;
                    String id = idCol >= 0 ? cursor.getString(idCol) : null;
                    String mime = mimeCol >= 0 ? cursor.getString(mimeCol) : null;
                    if (display == null || id == null
                            || DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                        continue;
                    }
                    /* Only the app's own takes are listed, matching the
                     * desktop storage_list() which globs ASREC_*.wav. */
                    if (display.startsWith("ASREC_") && display.endsWith(".wav")) {
                        out.add(display);
                        out.add(id);
                    }
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "listWavs failed", e);
        } finally {
            if (cursor != null) {
                cursor.close();
            }
        }
        return out.toArray(new String[0]);
    }

    public boolean exists(String uriString, String name) {
        return findDocument(tree(uriString), name) != null;
    }

    public boolean readToCache(String uriString, String name, String destPath) {
        Uri doc = findDocument(tree(uriString), name);
        if (doc == null) {
            return false;
        }
        File dest = new File(destPath);
        File parent = dest.getParentFile();
        if (parent != null && !parent.exists() && !parent.mkdirs()) {
            return false;
        }
        InputStream in = null;
        OutputStream out = null;
        try {
            in = getContentResolver().openInputStream(doc);
            out = new FileOutputStream(dest, false);
            if (in == null) {
                return false;
            }
            byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) > 0) {
                out.write(buffer, 0, n);
            }
            out.flush();
            return true;
        } catch (Exception e) {
            Log.w(TAG, "readToCache failed", e);
            return false;
        } finally {
            try {
                if (in != null) {
                    in.close();
                }
            } catch (Exception ignored) {
            }
            try {
                if (out != null) {
                    out.close();
                }
            } catch (Exception ignored) {
            }
        }
    }

    public boolean writeFromCache(String uriString, String name, String srcPath) {
        Uri tree = tree(uriString);
        if (tree == null) {
            return false;
        }
        Uri parent;
        try {
            parent = DocumentsContract.buildDocumentUriUsingTree(
                    tree, DocumentsContract.getTreeDocumentId(tree));
        } catch (Exception e) {
            Log.w(TAG, "invalid SAF tree URI", e);
            return false;
        }
        Uri created = null;
        boolean ok = false;
        /* try-with-resources folds close() errors into the result: a write
         * is only successful when the output stream closes cleanly. */
        try (InputStream in = new java.io.FileInputStream(new File(srcPath))) {
            /* Never open a document found by display name: it may be an
             * existing file from another client and "wt" would truncate it.
             * Only this call's createDocument URI is written (A4). */
            created = DocumentsContract.createDocument(
                    getContentResolver(), parent, "audio/wav", name);
            if (created == null) {
                return false;
            }
            try (OutputStream out = getContentResolver().openOutputStream(created, "w")) {
                if (out == null) {
                    return false;
                }
                byte[] buffer = new byte[8192];
                int n;
                while ((n = in.read(buffer)) > 0) {
                    out.write(buffer, 0, n);
                }
                out.flush();
            }
            ok = true;
        } catch (Exception e) {
            Log.w(TAG, "writeFromCache failed", e);
        } finally {
            if (!ok && created != null) {
                /* Compensating delete only of the document we created in
                 * this call; never delete by name. */
                try {
                    DocumentsContract.deleteDocument(getContentResolver(), created);
                } catch (Exception ignored) {
                    /* Keep a recovery hint in the log; the local staged file
                     * is retained by the native side on failure. */
                    Log.w(TAG, "could not remove incomplete SAF document " + created);
                }
            }
        }
        return ok;
    }

    public boolean deleteDoc(String uriString, String name) {
        Uri doc = findDocument(tree(uriString), name);
        if (doc == null) {
            return false;
        }
        try {
            return DocumentsContract.deleteDocument(getContentResolver(), doc);
        } catch (Exception e) {
            Log.w(TAG, "deleteDoc failed", e);
            return false;
        }
    }
}