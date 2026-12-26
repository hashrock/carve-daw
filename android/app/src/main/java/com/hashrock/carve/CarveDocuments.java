package com.hashrock.carve;

import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** The app's Documents folder -- the songs, the exports -- as a place of its
    own in the system's file picker and the Files app, which cannot see into an
    app's data otherwise: how a song is copied off the device, renamed, or
    deleted. What the iPad's Files app gives the same folder unasked. */
public final class CarveDocuments extends DocumentsProvider
{
    private static final String ROOT = "documents";
    private static final String PREFIX = ROOT + ":";   // then the path inside the folder

    private static final String[] ROOT_COLUMNS =
    {
        Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_TITLE, Root.COLUMN_ICON, Root.COLUMN_FLAGS
    };

    private static final String[] DOCUMENT_COLUMNS =
    {
        Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE,
        Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS
    };

    private static final int MAX_RECENT = 20;

    /** What `uri` names in here, or null for another app's. */
    static File fileOf (android.content.Context context, Uri uri)
    {
        if (! authority (context).equals (uri.getAuthority()) || ! DocumentsContract.isDocumentUri (context, uri))
            return null;

        try
        {
            return find (folder (context), DocumentsContract.getDocumentId (uri));
        }
        catch (FileNotFoundException e)
        {
            return null;
        }
    }

    private static String authority (android.content.Context context)
    {
        return context.getPackageName() + ".documents";
    }

    /** appfiles::documents(), in C++. */
    private static File folder (android.content.Context context)
    {
        return new File (context.getDataDir(), "Documents");
    }

    private File folder()
    {
        final File folder = folder (getContext());
        folder.mkdirs();
        return folder;
    }

    private static File find (File folder, String id) throws FileNotFoundException
    {
        if (! id.startsWith (PREFIX))
            throw new FileNotFoundException (id);

        final File file = new File (folder, id.substring (PREFIX.length()));

        // An id comes from outside: none may lead out of the folder.
        if (! isInside (folder, file) || ! file.exists())
            throw new FileNotFoundException (id);

        return file;
    }

    private static boolean isInside (File folder, File file)
    {
        try
        {
            final String outer = folder.getCanonicalPath();
            final String inner = file.getCanonicalPath();
            return inner.equals (outer) || inner.startsWith (outer + File.separator);
        }
        catch (IOException e)
        {
            return false;
        }
    }

    private String idOf (File file)
    {
        final String outer = folder().getPath();
        final String path = file.getPath();
        return PREFIX + (path.equals (outer) ? "" : path.substring (outer.length() + 1));
    }

    private static String typeOf (File file)
    {
        if (file.isDirectory())
            return Document.MIME_TYPE_DIR;

        final String name = file.getName();
        final int dot = name.lastIndexOf ('.');
        final String type = dot < 0 ? null : MimeTypeMap.getSingleton()
                                                 .getMimeTypeFromExtension (name.substring (dot + 1).toLowerCase (Locale.ROOT));
        return type != null ? type : "application/octet-stream";
    }

    private void add (MatrixCursor cursor, File file)
    {
        final boolean isRoot = file.equals (folder());
        int flags = 0;

        if (file.isDirectory())
            flags |= Document.FLAG_DIR_SUPPORTS_CREATE;
        else
            flags |= Document.FLAG_SUPPORTS_WRITE;

        if (! isRoot)
            flags |= Document.FLAG_SUPPORTS_DELETE | Document.FLAG_SUPPORTS_RENAME;

        cursor.newRow()
              .add (Document.COLUMN_DOCUMENT_ID, idOf (file))
              .add (Document.COLUMN_DISPLAY_NAME, isRoot ? getContext().getString (R.string.app_name) : file.getName())
              .add (Document.COLUMN_MIME_TYPE, typeOf (file))
              .add (Document.COLUMN_SIZE, file.isDirectory() ? null : file.length())
              .add (Document.COLUMN_LAST_MODIFIED, file.lastModified())
              .add (Document.COLUMN_FLAGS, flags);
    }

    private void changed (File folder)
    {
        getContext().getContentResolver()
                    .notifyChange (DocumentsContract.buildChildDocumentsUri (authority (getContext()), idOf (folder)), null);
    }

    @Override
    public boolean onCreate()
    {
        return true;
    }

    @Override
    public Cursor queryRoots (String[] projection)
    {
        final MatrixCursor cursor = new MatrixCursor (projection != null ? projection : ROOT_COLUMNS);
        cursor.newRow()
              .add (Root.COLUMN_ROOT_ID, ROOT)
              .add (Root.COLUMN_DOCUMENT_ID, idOf (folder()))
              .add (Root.COLUMN_TITLE, getContext().getString (R.string.app_name))
              .add (Root.COLUMN_ICON, R.mipmap.icon)
              .add (Root.COLUMN_FLAGS, Root.FLAG_LOCAL_ONLY | Root.FLAG_SUPPORTS_CREATE
                                         | Root.FLAG_SUPPORTS_IS_CHILD | Root.FLAG_SUPPORTS_RECENTS);
        return cursor;
    }

    @Override
    public Cursor queryDocument (String id, String[] projection) throws FileNotFoundException
    {
        final MatrixCursor cursor = new MatrixCursor (projection != null ? projection : DOCUMENT_COLUMNS);
        add (cursor, find (folder(), id));
        return cursor;
    }

    @Override
    public Cursor queryChildDocuments (String id, String[] projection, String order) throws FileNotFoundException
    {
        final MatrixCursor cursor = new MatrixCursor (projection != null ? projection : DOCUMENT_COLUMNS);
        final File[] files = find (folder(), id).listFiles();

        if (files != null)
            for (File file : files)
                if (! file.isHidden())
                    add (cursor, file);

        cursor.setNotificationUri (getContext().getContentResolver(),
                                   DocumentsContract.buildChildDocumentsUri (authority (getContext()), id));
        return cursor;
    }

    /** What the picker opens on: so the last songs are there without looking. */
    @Override
    public Cursor queryRecentDocuments (String rootId, String[] projection)
    {
        final MatrixCursor cursor = new MatrixCursor (projection != null ? projection : DOCUMENT_COLUMNS);
        final List<File> files = new ArrayList<>();
        collect (folder(), files);
        files.sort ((a, b) -> Long.compare (b.lastModified(), a.lastModified()));

        for (File file : files.subList (0, Math.min (MAX_RECENT, files.size())))
            add (cursor, file);

        return cursor;
    }

    private static void collect (File folder, List<File> into)
    {
        final File[] files = folder.listFiles();

        if (files == null)
            return;

        for (File file : files)
        {
            if (file.isHidden())
                continue;

            if (file.isDirectory())
                collect (file, into);
            else
                into.add (file);
        }
    }

    @Override
    public String getDocumentType (String id) throws FileNotFoundException
    {
        return typeOf (find (folder(), id));
    }

    @Override
    public boolean isChildDocument (String parent, String id)
    {
        try
        {
            return isInside (find (folder(), parent), find (folder(), id));
        }
        catch (FileNotFoundException e)
        {
            return false;
        }
    }

    @Override
    public ParcelFileDescriptor openDocument (String id, String mode, CancellationSignal signal) throws FileNotFoundException
    {
        return ParcelFileDescriptor.open (find (folder(), id), ParcelFileDescriptor.parseMode (mode));
    }

    @Override
    public String createDocument (String parent, String type, String name) throws FileNotFoundException
    {
        final File into = find (folder(), parent);
        final File file = unused (into, name);

        try
        {
            if (! isInside (into, file) || ! (Document.MIME_TYPE_DIR.equals (type) ? file.mkdir() : file.createNewFile()))
                throw new FileNotFoundException (name);
        }
        catch (IOException e)
        {
            throw new FileNotFoundException (name);
        }

        changed (into);
        return idOf (file);
    }

    @Override
    public String renameDocument (String id, String name) throws FileNotFoundException
    {
        final File from = find (folder(), id);
        final File to = new File (from.getParentFile(), name);

        if (from.equals (folder()) || ! isInside (from.getParentFile(), to) || to.exists() || ! from.renameTo (to))
            throw new FileNotFoundException (name);

        changed (from.getParentFile());
        return idOf (to);
    }

    @Override
    public void deleteDocument (String id) throws FileNotFoundException
    {
        final File file = find (folder(), id);

        if (file.equals (folder()) || ! delete (file))
            throw new FileNotFoundException (id);

        changed (file.getParentFile());
    }

    private static boolean delete (File file)
    {
        final File[] inside = file.listFiles();

        if (inside != null)
            for (File each : inside)
                delete (each);

        return file.delete();
    }

    private static File unused (File folder, String name)
    {
        final int dot = name.lastIndexOf ('.');
        final String stem = dot > 0 ? name.substring (0, dot) : name;
        final String extension = dot > 0 ? name.substring (dot) : "";
        File file = new File (folder, name);

        for (int i = 2; file.exists(); ++i)
            file = new File (folder, stem + " (" + i + ")" + extension);

        return file;
    }
}
