// Windows .NET Framework helper. Archive names are metadata only. The only
// filenames written by this process are numeric indices in a private directory.
using System;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Globalization;

static class ZipReader
{
    static int Main(string[] args)
    {
        try {
            Console.OutputEncoding = new UTF8Encoding(false);
            using (var stream = File.OpenRead(args[0])) {
                if (!stream.CanSeek)
                    throw new IOException("ZIP browsing requires a seekable archive.");
                using (var zip = new ZipArchive(stream, ZipArchiveMode.Read)) {
                    if (args.Length == 1) {
                        for (int i = 0; i < zip.Entries.Count; ++i) {
                            var entry = zip.Entries[i];
                            Console.WriteLine("{0}\t{1}\t{2}", i, entry.Length,
                                Convert.ToBase64String(Encoding.UTF8.GetBytes(entry.FullName)));
                        }
                        return 0;
                    }
                    string line;
                    while ((line = Console.ReadLine()) != null) {
                        var fields = line.Split('\t');
                        int index = int.Parse(fields[0], CultureInfo.InvariantCulture);
                        var entry = zip.Entries[index];
                        if (entry.Length != long.Parse(fields[1], CultureInfo.InvariantCulture)
                            || fields[2] != Convert.ToBase64String(Encoding.UTF8.GetBytes(entry.FullName)))
                            throw new IOException("The archive changed. Reopen it and try again.");
                        var path = Path.Combine(args[1], index.ToString(CultureInfo.InvariantCulture));
                        using (var input = entry.Open())
                        using (var output = new FileStream(path, FileMode.CreateNew, FileAccess.Write)) {
                            byte[] block = new byte[65536];
                            int count;
                            while ((count = input.Read(block, 0, block.Length)) > 0) {
                                if (count > entry.Length - output.Length)
                                    throw new InvalidDataException("Entry exceeds its declared size.");
                                output.Write(block, 0, count);
                            }
                            if (output.Length != entry.Length)
                                throw new InvalidDataException("Incomplete archive entry.");
                        }
                    }
                }
            }
            return 0;
        } catch (Exception error) {
            Console.Error.WriteLine(error.Message);
            return 1;
        }
    }
}
