# Pawn yang Sudah Dimodifikasi — REFERENCE.md
## Referensi Fitur Modern dan Pengembangan Bahasa Pawn

> Dokumen ini menjelaskan fitur-fitur modern yang ditambahkan pada Pawn yang Sudah Dimodifikasi berdasarkan source code, dokumentasi referensi, dan test fixture pada snapshot compiler yang diperiksa. Contoh menggunakan kasus pemrograman umum—inventaris, transaksi, dokumen, konfigurasi, dan pengolahan data—bukan API game atau objek `Player`.

## Daftar Isi

1. [Gambaran Umum](#gambaran-umum)
2. [Strict Type System](#1-strict-type-system)
3. [Object-Oriented Programming](#2-object-oriented-programming-oop)
4. [Dot Operator untuk OOP dan JSON](#3-dot-operator-untuk-oop-dan-json)
5. [JSON Native](#4-json-native)
6. [Namespace](#5-namespace)
7. [Dynamic Slice](#6-dynamic-slice)
8. [Ownership, Borrowing, dan Deterministic Destruction](#7-ownership-borrowing-dan-deterministic-destruction)
9. [Nested Inline Function dan Scope Capture](#8-nested-inline-function-dan-scope-capture)
10. [Modern Compiler Diagnostics](#9-modern-compiler-diagnostics)
11. [Compiler Cache dan Precompiled State](#10-compiler-cache-dan-precompiled-state)
12. [Built-in File I/O (`readFile` dan `writeFile`)](#11-built-in-file-io-readfile-dan-writefile)
13. [Async / Await dan Tipe `Task`](#12-async--await-dan-tipe-task)
14. [Kompatibilitas Pawn yang Sudah Dimodifikasi dengan Pawn Klasik](#kompatibilitas-pawn-yang-sudah-dimodifikasi-dengan-pawn-klasik)
15. [Referensi](#referensi)

---

## Gambaran Umum

### Pawn Klasik

Pawn Klasik adalah bahasa pemrograman *embedded scripting* dengan sintaks yang menyerupai C. Bahasa ini dirancang agar dapat ditanamkan ke dalam aplikasi lain, sehingga script dapat menjalankan logika tertentu dan berinteraksi dengan fasilitas yang disediakan oleh aplikasi host.

Source code Pawn Klasik tidak dijalankan langsung sebagai program native. Compiler menerjemahkannya menjadi P-Code atau bytecode yang kemudian dieksekusi oleh *Abstract Machine* (AMX). Desain ini mengutamakan runtime yang kecil, eksekusi yang deterministik, dan integrasi yang relatif ringan dengan aplikasi host.

Secara dasar, Pawn Klasik menggunakan beberapa elemen berikut:

- `new` untuk mendeklarasikan variabel.
- Array untuk menyimpan kumpulan nilai. Array multidimensi juga tersedia.
- Tag seperti `Float:` dan `bool:` untuk menandai maksud atau kategori nilai.
- Fungsi dengan parameter dan nilai kembalian.
- Struktur kendali seperti `if`, `for`, `while`, dan `switch`.
- `stock`, `public`, dan `native` untuk kebutuhan deklarasi fungsi yang berbeda.
- `#include`, `#define`, dan directive preprocessor untuk mengorganisasi serta memproses source code.

Tag Pawn perlu dibedakan dari tipe data ketat pada bahasa modern. Pada Pawn Klasik, nilai pada dasarnya disimpan dalam unit data bernama *cell*. Tag membantu compiler memeriksa kesesuaian penggunaan nilai, tetapi tidak membentuk sistem tipe eksplisit seperti `int`, `string`, atau tipe class yang diperiksa secara ketat.

### Sintaks dasar Pawn Klasik

Contoh berikut hanya memperlihatkan bentuk umum deklarasi variabel, array, fungsi, tag, dan percabangan. Ini bukan daftar lengkap sintaks Pawn Klasik.

```pawn
new quantity = 5;
new Float:price = 125.0;
new numbers[3] = {10, 20, 30};

stock Float:CalculateSubtotal(Float:unitPrice, amount) {
    return unitPrice * amount;
}

main() {
    new Float:subtotal = CalculateSubtotal(price, quantity);

    if (quantity > 0) {
        subtotal = subtotal + numbers[0];
    }
}
````

Pada contoh tersebut, `Float:` merupakan tag yang menandai nilai pecahan, sedangkan `numbers` adalah array dengan tiga elemen. Fungsi `CalculateSubtotal` menerima parameter dan mengembalikan nilai bertag `Float:`. Bentuk deklarasi ini merupakan gaya Pawn Klasik, bukan sintaks tipe eksplisit yang diperkenalkan oleh Pawn yang Sudah Dimodifikasi.

### **Batasan desain Pawn Klasik**

Pawn Klasik memiliki batasan yang berkaitan dengan tujuan awalnya sebagai bahasa skrip tertanam. Beberapa hal yang perlu dipahami sebelum membahas pengembangannya adalah:

- **Model data berbasis cell:** Pawn Klasik tidak menggunakan sistem tipe data umum seperti bahasa yang memiliki tipe integer, string, dan object dengan representasi masing-masing. Tag memberikan pemeriksaan penggunaan, tetapi bukan pengganti sistem tipe ketat.
- **Array sebagai struktur data utama:** Pawn Klasik tidak menyediakan konstruksi `struct` atau `class` seperti bahasa OOP pada umumnya. Array, tag, dan indeks simbolis dapat digunakan untuk menyusun data dengan bentuk yang lebih terstruktur, tetapi pendekatan tersebut tidak sama dengan class yang memiliki field, method, dan aturan akses.
- **String berbasis array:** string pada model klasik direpresentasikan melalui array karakter, bukan tipe string dinamis bawaan bahasa.
- **Pengelolaan memori terbatas pada lingkungan abstrak:** bahasa ini tidak menyediakan pointer umum, alokasi memori dinamis bebas, atau akses langsung ke sistem operasi dan perangkat keras dari script. Kebutuhan tersebut bergantung pada fasilitas yang diekspos oleh aplikasi host.
- **Library bergantung pada host:** Pawn Klasik tidak membawa standard library umum yang lengkap untuk semua kebutuhan aplikasi. Fungsi seperti akses database, jaringan, filesystem, atau API khusus aplikasi biasanya disediakan melalui native function atau library tambahan.
- **Abstraksi tingkat bahasa lebih sederhana:** beberapa pola seperti pengelompokan kode, pengelolaan koleksi, dan pengaturan masa hidup resource umumnya memerlukan array, fungsi, konvensi pemrograman, atau bantuan library/plugin.

Batasan tersebut bukan berarti Pawn Klasik tidak dapat digunakan untuk membuat program yang kompleks. Bahasa ini memang memprioritaskan ukuran runtime, prediktabilitas, dan integrasi dengan host daripada menyediakan seluruh fasilitas bahasa pemrograman umum.

### **Pawn yang Sudah Dimodifikasi**

Pawn yang Sudah Dimodifikasi merupakan pengembangan pada level compiler terhadap fondasi Pawn Klasik. Tujuannya adalah memperluas cara programmer menulis dan memeriksa script, tanpa menghilangkan pola Pawn Klasik yang masih dibutuhkan.

Pengembangan ini menambahkan sejumlah kemampuan yang dikenali langsung oleh compiler, antara lain:

- Strict Type System.
- Object-Oriented Programming (OOP).
- Dot operator untuk member class dan property JSON.
- JSON sebagai tipe data bahasa.
- Namespace.
- Dynamic Slice.
- Ownership dan Borrowing.
- Nested Inline Function dan Scope Capture.
- Modern Compiler Diagnostics.
- Compiler Cache dan Precompiled State.
- Built-in File I/O (`readFile` dan `writeFile`).
- Async / Await dan tipe `Task`.

Perbedaan pentingnya terletak pada lapisan implementasi. Sebagian kebutuhan yang sebelumnya ditangani dengan pola array, fungsi, atau library kini memperoleh dukungan sintaks dan pemeriksaan di compiler. Contohnya, Pawn Klasik dapat menyusun data menggunakan array dan fungsi terpisah, sedangkan Pawn yang Sudah Dimodifikasi menyediakan deklarasi `class` dengan field dan method. Keduanya tidak boleh dianggap sebagai sintaks atau mekanisme yang sama.

Fitur-fitur Pawn yang Sudah Dimodifikasi akan dibahas pada bagian berikutnya. Setiap pembahasan membedakan kemampuan bahasa Pawn Klasik, dukungan library yang relevan, dan fitur yang benar-benar ditambahkan pada compiler dalam repository ini.

### **Contoh gaya Pawn yang Sudah Dimodifikasi**

```pawn
class Product {
    name: string;
    stock: int = 0;

    constructor(name: string, stock: int) {
        this.name = name;
        this.stock = stock;
    }

    AddStock(amount: int) {
        this.stock += amount;
    }

    GetStock(): int {
        return this.stock;
    }
}

main() {
    new item: Product = new Product("Keyboard", 12);
    item.AddStock(5);

    assert(item.GetStock() == 17);
}
```

## **1. Strict Type System**

### **Penjelasan**

Strict Type System memungkinkan programmer menyatakan tipe data secara eksplisit pada variabel, parameter fungsi, nilai kembalian fungsi, dan field class.

Tipe yang terlihat pada implementasi Pawn yang Sudah Dimodifikasi meliputi:

| Tipe       | Kegunaan                            |
| ---------- | ----------------------------------- |
| `int`      | Bilangan bulat                      |
| `float`    | Bilangan pecahan                    |
| `bool`     | Nilai benar atau salah              |
| `string`   | String dinamis                      |
| `json`     | Nilai JSON                          |
| `Task`     | Handle hasil operasi asinkron       |
| `any`      | Nilai fleksibel                     |
| Tipe class | Handle instance dari class tertentu |

Anotasi variabel dan parameter menggunakan pola `nama: tipe`, sedangkan tipe kembalian fungsi ditulis setelah daftar parameter.

Pawn Klasik memiliki tag seperti `Float:` dan `bool:`, tetapi tag Pawn tidak sama dengan sistem tipe eksplisit Pawn yang Sudah Dimodifikasi. Tag klasik terutama membantu membedakan kategori nilai dalam aturan compiler; Pawn yang Sudah Dimodifikasi menambahkan pemeriksaan tipe yang lebih langsung pada deklarasi, parameter, return, field, JSON, string, dan class.

### **Kegunaan**

- Menentukan tipe data yang diterima dan dikembalikan fungsi.
- Menjelaskan kontrak data antarfungsi.
- Mengurangi kesalahan akibat penggunaan tipe yang tidak sesuai.
- Membantu pembaca memahami maksud suatu variabel tanpa menelusuri seluruh program.

### **Contoh penggunaan: kalkulasi invoice**

```pawn
stock CalculateSubtotal(price: float, quantity: int): float {
    return price * quantity;
}

stock IsEligibleForDiscount(total: float): bool {
    return total >= 500000.0;
}

main() {
    new price: float = 125000.0;
    new quantity: int = 5;

    new subtotal: float = CalculateSubtotal(price, quantity);
    new eligible: bool = IsEligibleForDiscount(subtotal);

    assert(subtotal == 625000.0);
    assert(eligible == true);
}
```

### **Perbandingan dengan Pawn Klasik dan library**

Pada Pawn Klasik, programmer dapat menggunakan tag dan deklarasi tanpa anotasi tipe:

```pawn
new quantity = 5;
new Float:price = 125000.0;

stock Float:CalculateSubtotal(Float:price, quantity) {
    return price * quantity;
}
```

Pendekatan klasik tetap berguna dan tetap didukung untuk kode Pawn Klasik. Namun, deklarasi tersebut tidak memberikan cakupan pemeriksaan yang sama dengan anotasi tipe Pawn yang Sudah Dimodifikasi. Library seperti PawnPlus dapat menyediakan tipe runtime tambahan—misalnya string atau koleksi dinamis—tetapi tipe runtime dari plugin tidak otomatis menjadi sistem tipe statis yang diperiksa compiler.

### **Manfaat**

- Kesalahan tipe dapat ditemukan saat kompilasi.
- Kontrak fungsi lebih eksplisit.
- Kode lebih mudah dibaca dan dirawat.
- Informasi tipe dapat dimanfaatkan oleh editor dan tooling.
- Programmer tetap dapat menggunakan `any` atau gaya Pawn Klasik ketika fleksibilitas diperlukan.

## **2. Object-Oriented Programming (OOP)**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi menyediakan sintaks `class` untuk menggabungkan data dan perilaku dalam satu tipe. Fitur yang ditunjukkan oleh source dan test fixture meliputi:

- Deklarasi `class`.
- Field dan method.
- Constructor dan destructor.
- Access modifier `public` dan `private`.
- Referensi instance melalui `this`.
- Pembuatan instance menggunakan `new`.
- Penghapusan instance menggunakan `delete`.
- Pewarisan melalui `extends` dan kontrak polimorfik melalui `interface` + `implements` (mendukung banyak interface sekaligus dan pewarisan antar-interface).
- Pemanggilan constructor dan method parent menggunakan `super(...)` dan `super.Method(...)`.
- Virtual method (`virtual` / `override`), dynamic dispatch saat runtime, serta virtual destructor.
- Pemeriksaan tipe instance class dan kontrak implementasi interface saat kompilasi.

Class dapat memiliki nilai default pada field. Method dapat menerima parameter bertipe dan memiliki tipe kembalian.

### **Kegunaan**

OOP berguna untuk memodelkan entitas yang memiliki data dan operasi terkait. Contohnya rekening bank, produk, dokumen, transaksi, perangkat, dan komponen aplikasi.

### **Contoh penggunaan: rekening bank**

```pawn
class BankAccount {
    public owner: string;
    private balance: int = 0;

    constructor(owner: string, initialBalance: int = 0) {
        this.owner = owner;
        this.balance = initialBalance;
    }

    Deposit(amount: int) {
        if (amount > 0) {
            this.balance += amount;
        }
    }

    Withdraw(amount: int): bool {
        if (amount <= 0 || amount > this.balance) {
            return false;
        }

        this.balance -= amount;
        return true;
    }

    GetBalance(): int {
        return this.balance;
    }
}

main() {
    new account: BankAccount = new BankAccount("Nadia", 100000);

    account.Deposit(50000);
    assert(account.Withdraw(25000) == true);
    assert(account.GetBalance() == 125000);

    delete account;
}
```

Field `balance` bersifat private. Kode di luar class tidak dapat mengaksesnya secara langsung dan harus menggunakan method yang disediakan class.

### **Contoh penggunaan inheritance: dokumen dan invoice**

```pawn
class Document {
    title: string;

    constructor(title: string) {
        this.title = title;
    }

    GetTitle(): string {
        return this.title;
    }
}

class Invoice extends Document {
    invoiceNumber: string;

    constructor(title: string, number: string) {
        super(title);
        this.invoiceNumber = number;
    }

    GetInvoiceNumber(): string {
        return this.invoiceNumber;
    }
}

main() {
    new invoice: Invoice =
        new Invoice("Pembelian Perangkat", "INV-2026-001");

    assert(invoice.GetTitle() == "Pembelian Perangkat");
    assert(invoice.GetInvoiceNumber() == "INV-2026-001");

    delete invoice;
}
```

### **Perbandingan dengan Pawn Klasik dan library**

Pawn Klasik tidak memiliki deklarasi `class` bawaan seperti Pawn yang Sudah Dimodifikasi. Programmer biasanya menyusun data menggunakan array, tag, enum, dan fungsi yang menerima indeks atau array tersebut. Pola itu dapat bekerja, tetapi hubungan antara data dan fungsi tidak dibentuk sebagai class dengan constructor, destructor, access modifier, dan pemeriksaan tipe.

PawnPlus menyediakan reflection dan dynamic structures. Fitur tersebut membantu membangun struktur data dinamis, tetapi tidak boleh dianggap identik dengan class Pawn yang Sudah Dimodifikasi. Pawn yang Sudah Dimodifikasi menyediakan deklarasi class dan pemeriksaan member sebagai bagian dari bahasa/compiler.

### **Manfaat**

- Data dan operasi terkait berada dalam satu struktur.
- Encapsulation membatasi akses ke data internal.
- Class dapat digunakan kembali dan dikembangkan melalui inheritance.
- Constructor dan destructor menyediakan pengelolaan siklus hidup instance.
- Pemeriksaan tipe class membantu mencegah penggunaan instance yang tidak sesuai.

> **Virtual method & dynamic dispatch:** Class mendukung modifier `virtual` dan `override` pada method maupun destructor, serta `super.Method(...)` untuk pemanggilan statis ke implementasi parent. Ketika method `virtual` dipanggil melalui variabel atau parameter bertipe base class (termasuk `this.Method()` di dalam base class dan `delete` / `<owned>` cleanup pada virtual destructor), compiler melakukan dynamic dispatch berdasarkan `class_id` runtime objek.

### **Contoh penggunaan virtual method dan dynamic dispatch**

```pawn
class Document {
    title: string;

    constructor(title: string) {
        this.title = title;
    }

    virtual GetKind(): string {
        return "Document";
    }

    virtual CalculateFee(amount: int): int {
        return amount;
    }

    Describe(): string {
        return this.GetKind() + ":" + this.title;
    }
}

class Invoice extends Document {
    extra: int = 0;

    constructor(title: string, extra: int) {
        super(title);
        this.extra = extra;
    }

    override GetKind(): string {
        return "Invoice";
    }

    override CalculateFee(amount: int): int {
        return super.CalculateFee(amount) + this.extra;
    }
}

stock EvaluateFee(doc: Document, amount: int): int {
    return doc.CalculateFee(amount); // dynamic dispatch sesuai tipe runtime
}

main() {
    new doc: Document = new Invoice("INV-2026-001", 5000);

    assert(doc.GetKind() == "Invoice");
    assert(doc.Describe() == "Invoice:INV-2026-001");
    assert(EvaluateFee(doc, 100000) == 105000);

    delete doc;
}
```

### **Contoh penggunaan `interface` dan `implements`**

```pawn
interface Printable {
    Print(): string;
}

interface Discountable {
    GetDiscount(amount: int): int;
}

class Receipt implements Printable, Discountable {
    code: string;
    flatDiscount: int;

    constructor(code: string, flatDiscount: int) {
        this.code = code;
        this.flatDiscount = flatDiscount;
    }

    Print(): string {
        return "Receipt:" + this.code;
    }

    GetDiscount(amount: int): int {
        return (amount > this.flatDiscount) ? this.flatDiscount : amount;
    }
}

stock Render(p: Printable): string {
    return p.Print(); // dynamic dispatch ke class implementor
}

main() {
    new p: Printable = new Receipt("RCP-001", 10000);
    assert(Render(p) == "Receipt:RCP-001");
    delete p;
}
```

## **3. Dot Operator untuk OOP dan JSON**

### **Penjelasan**

Dot operator (`.`) menyediakan sintaks akses member yang konsisten. Compiler menentukan makna akses berdasarkan tipe ekspresi di sebelah kiri operator.

- Pada instance class, dot operator mengakses field atau memanggil method.
- Pada nilai JSON, dot operator membaca atau mengubah property object JSON.
- Akses dapat dirangkai untuk menelusuri struktur bertingkat.
- Akses array dapat digabungkan dengan dot operator, misalnya `order.items[0].name`.

Dengan demikian, dot operator bukan hanya pemanis sintaks. Ia menjadi satu bentuk akses yang dipahami compiler untuk dua model data berbeda.

### **Kegunaan**

Dot operator membuat kode lebih ringkas dan mudah dibaca ketika bekerja dengan object class maupun data JSON. Programmer tidak perlu terus-menerus menulis fungsi getter atau setter hanya untuk mengambil property yang berada di dalam struktur bertingkat.

### **Contoh penggunaan: akses field dan method class**

```pawn
class Product {
    name: string;
    price: int;

    constructor(name: string, price: int) {
        this.name = name;
        this.price = price;
    }

    GetLabel(): string {
        return this.name;
    }
}

class ShoppingCart {
    product: Product;
    quantity: int;

    constructor(product: Product, quantity: int) {
        this.product = product;
        this.quantity = quantity;
    }

    GetTotal(): int {
        return this.product.price * this.quantity;
    }
}

main() {
    new product: Product = new Product("Mechanical Keyboard", 750000);
    new cart: ShoppingCart = new ShoppingCart(product, 2);

    assert(cart.product.name == "Mechanical Keyboard");
    assert(cart.product.GetLabel() == "Mechanical Keyboard");
    assert(cart.GetTotal() == 1500000);

    cart.product.price = 700000;
    assert(cart.GetTotal() == 1400000);

    delete cart;
}
```

### **Contoh penggunaan: akses JSON bertingkat**

```pawn
main() {
    new order: json = {
        id: "ORD-2026-001",
        customer: {
            name: "Nadia",
            city: "Makassar"
        },
        items: [
            { name: "Keyboard", quantity: 1, price: 350000 },
            { name: "Mouse", quantity: 2, price: 150000 }
        ]
    };

    new customerName: string = order.customer.name;
    new city: string = order.customer.city;
    new firstItem: string = order.items[0].name;

    assert(customerName == "Nadia");
    assert(city == "Makassar");
    assert(firstItem == "Keyboard");

    order.customer.city = "Gowa";
    order.items[0].quantity = 2;

    assert(order.customer.city == "Gowa");
    assert(order.items[0].quantity == 2);
}
```

### **Perbandingan dengan library dan pola Pawn lama**

Pada OOP, Pawn Klasik biasanya memerlukan pola array/tag dan fungsi terpisah. Library tidak dapat menambahkan semantik class compiler yang sama hanya dengan menyediakan fungsi helper.

Pada JSON, perbedaan ergonominya terlihat jelas. Library [Southclaws/pawn-json](https://github.com/Southclaws/pawn-json) menggunakan node dan fungsi eksplisit. Untuk membaca property bersarang, programmer mengambil node object terlebih dahulu, kemudian membaca nilai melalui fungsi seperti `JSON_GetObject` dan `JSON_GetString`:

```pawn
// Pola library pawn-json:
new Node:customer;
new name[64];

JSON_GetObject(order, "customer", customer);
JSON_GetString(customer, "name", name);
```

Pawn yang Sudah Dimodifikasi dapat mengekspresikan akses yang sama dengan:

```pawn
// Pola Pawn yang Sudah Dimodifikasi:
new name: string = order.customer.name;
```

Kedua pendekatan tidak memiliki API atau ABI yang sama. Contoh library di atas mengikuti pola API `pawn-json`; contoh Pawn yang Sudah Dimodifikasi menggunakan tipe dan dot access yang disediakan compiler/runtime Pawn yang Sudah Dimodifikasi.

### **Manfaat**

- Sintaks akses object menjadi lebih natural.
- Field dan method class menggunakan pola yang familiar.
- Property JSON dapat dibaca dan diubah tanpa rangkaian getter/setter manual.
- Struktur bertingkat lebih mudah dipahami.
- Akses array dan property dapat digabungkan dalam satu ekspresi.
- Satu operator mendukung dua model data dengan perilaku yang ditentukan compiler berdasarkan tipe.

## **4. JSON Native**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi menyediakan tipe `json` dan sintaks literal untuk membuat object maupun array JSON langsung di dalam kode. Struktur JSON dapat berisi object bersarang, array, string, angka, boolean, dan `null`.

Operasi yang terlihat pada implementasi dan test fixture mencakup:

- Membuat object dan array JSON melalui literal.
- Membaca nilai melalui dot operator, key, atau index.
- Mengubah property object dan elemen array.
- Menambahkan elemen array menggunakan `json_push`.
- Mengukur jumlah elemen menggunakan `len`.
- Mengubah JSON menjadi string menggunakan `json_stringify`.
- Membuat JSON dari string menggunakan `json_parse`.
- Memeriksa jenis nilai menggunakan `json_type`.

### **Kegunaan**

JSON banyak digunakan untuk konfigurasi aplikasi, data API, payload komunikasi, metadata, penyimpanan semi-terstruktur, dan pertukaran informasi antarsistem.

### **Contoh penggunaan: data pesanan**

```pawn
main() {
    new order: json = {
        id: "ORD-2026-001",
        customer: {
            name: "Nadia",
            city: "Makassar"
        },
        items: [
            { sku: "KB-01", name: "Keyboard", quantity: 1, price: 350000 },
            { sku: "MS-02", name: "Mouse", quantity: 2, price: 150000 }
        ],
        paid: false
    };

    new customerName: string = order.customer.name;
    new firstItem: string = order.items[0].name;

    order.paid = true;
    order.customer.city = "Gowa";

    json_push(order.items, {
        sku: "PAD-03",
        name: "Mouse Pad",
        quantity: 1,
        price: 50000
    });

    assert(customerName == "Nadia");
    assert(firstItem == "Keyboard");
    assert(order.paid == true);
    assert(len(order.items) == 3);
}
```

### **Contoh penggunaan: parsing dan serialisasi**

```pawn
main() {
    new raw: string =
        "{\"service\":\"inventory\",\"enabled\":true,\"retry\":3}";

    new config: json = json_parse(raw);

    new service: string = config.service;
    new enabled: bool = config.enabled;
    new retry: int = config.retry;

    new output: string = json_stringify(config);

    assert(service == "inventory");
    assert(enabled == true);
    assert(retry == 3);
}
```

### **Format Specifier JSON (`%j` dan `j`)**

Compiler menyediakan format specifier khusus untuk memformat atau meneruskan nilai `json` melalui string format pada fungsi variadic:

| Fungsi | Specifier | Perilaku | Target / Hasil |
| --- | --- | --- | --- |
| `printf`, `format`, dan fungsi format `%` lainnya | `%j` | Compiler menulis ulang `%j` menjadi `%s` di bytecode AMX dan men-serialize argumen via `json_stringify` (mendukung width/precision seperti `%.20j`, `%-15j`, serta escape `%%j`) | Output string JSON valid (`{"a":1}`, `[1,2]`, `"teks"`, `true`, `null`) |
| `printf`, `format` (elemen JSON) | `%s`, `%d`/`%i`/`%x`/`%c`, `%f` | Elemen JSON otomatis di-unbox sesuai specifier (`%s` tanpa tanda kutip, `%d`/`%i` ke integer, `%f` ke float) | Nilai elemen langsung sesuai tipe format |
| `CallLocalFunction`, `SetTimerEx` | `j` (tanpa `%`) | Compiler menulis ulang `j` menjadi `i` pada argumen format dan mengirim handle `json` secara langsung (1 cell, zero-copy dalam AMX yang sama) | Callback menerima parameter bertipe `json`, mis. `public OnOrderEvent(id, data: json)` |
| `CallRemoteFunction` | `j` (tanpa `%`) | Compiler menulis ulang `j` menjadi `s` dan mengirim hasil serialisasi `json_stringify` agar aman lintas AMX/script | Callback menerima string JSON (`const data[]`) yang dapat di-`json_parse` |

```pawn
forward OnOrderUpdated(orderId, payload: json);
public OnOrderUpdated(orderId, payload: json) {
    printf("Order #%d: %j (kota=%s, total=%d)\n",
        orderId, payload, payload.city, payload.total);
    return 1;
}

main() {
    new payload: json = { city: "Makassar", total: 350000 };

    // Format string (%j) pada printf / format
    printf("Payload JSON: %j\n", payload);

    // Specifier 'j' pada CallLocalFunction / SetTimerEx (handle JSON langsung)
    CallLocalFunction("OnOrderUpdated", "dj", 101, payload);
}
```

### **VM-Native C JSON & `.env` Engine (`amxjson`)**

Pada VM yang diperbarui (`amxrun` dan `pawnruns`), seluruh operasi JSON dan parser `.env` (`__json_*`, `__file_parse_auto`, `__json_stringify`, `__json_clone`, `__json_destroy`) dijalankan langsung oleh engine C native (`amxjson.c`) — bukan lagi interpreter pure-Pawn yang disisipkan ke bytecode:

- **Alokasi memori asli (`malloc`/`realloc`/`free`):** node JSON disimpan pada heap C di VM tanpa membebani array statis `__rt_heap` milik AMX. Saat variabel `json<owned>` keluar dari scope, `__json_destroy` langsung membebaskan seluruh subtree node secara rekursif ke RAM host.
- **Lazy hydration untuk global JSON literal:** deklarasi global seperti `new g_config: json = { ... };` tetap di-encode pada segmen DATA saat kompilasi, lalu otomatis di-import ke node C pada akses atau mutasi pertama sehingga pembacaan dan mutasi runtime bekerja konsisten.
- **Ukuran bytecode & performa:** pemindahan engine JSON ke VM memangkas ukuran kode `.amx` secara signifikan (pada fixture `json_basic.pwn` `-O1`, ukuran segmen kode turun **67%** dari `39,152 B` menjadi `13,048 B` dengan waktu eksekusi ~6x lebih cepat).

### **Perbandingan dengan library pawn-json**

Library [Southclaws/pawn-json](https://github.com/Southclaws/pawn-json) menyediakan API JSON berbasis `Node:`. Programmer membangun object dengan `JSON_Object`, `JSON_String`, `JSON_Int`, dan `JSON_Array`, lalu membaca property menggunakan fungsi seperti `JSON_GetString`, `JSON_GetInt`, `JSON_GetObject`, dan `JSON_GetArray`.

Contoh membangun data dengan library:

```pawn
// Pola library pawn-json:
new Node:order = JSON_Object(
    "customer",
    JSON_Object(
        "name", JSON_String("Nadia")
    ),
    "total",
    JSON_Int(350000)
);

new Node:customer;
new customerName[64];

JSON_GetObject(order, "customer", customer);
JSON_GetString(customer, "name", customerName);
```

Dengan Pawn yang Sudah Dimodifikasi, struktur yang sama dapat ditulis sebagai literal dan dibaca langsung:

```pawn
// Pola Pawn yang Sudah Dimodifikasi:
new order: json = {
    customer: {
        name: "Nadia"
    },
    total: 350000
};

new customerName: string = order.customer.name;
```

Perbedaannya adalah model pemrogramannya: `pawn-json` mengekspos API plugin/library berbasis node, sedangkan Pawn yang Sudah Dimodifikasi menyediakan tipe `json`, literal, akses property, dan operasi JSON sebagai bagian dari pengalaman bahasa. Ini bukan klaim bahwa Pawn yang Sudah Dimodifikasi menggunakan implementasi internal atau kompatibilitas API `pawn-json`.

### **Manfaat**

- Struktur JSON dapat dibuat langsung tanpa menyusun string manual.
- Object dan array dapat diakses dengan sintaks ringkas.
- JSON bertingkat lebih mudah dikelola.
- Parsing dan serialisasi tersedia sebagai fasilitas Pawn yang Sudah Dimodifikasi.
- Memudahkan integrasi dengan API dan sistem lain yang menggunakan JSON.

## **5. Namespace**

### **Penjelasan**

Namespace menyediakan ruang nama untuk mengelompokkan fungsi dan deklarasi lain agar nama tidak mudah bertabrakan antar-modul.

Anggota namespace dapat diakses menggunakan operator `::`. Namespace dapat dibuat bersarang. `using namespace` juga tersedia untuk membawa nama dari namespace ke ruang lingkup pemakaian.

### **Kegunaan**

Namespace berguna pada proyek yang memiliki banyak modul dengan nama fungsi atau konstanta yang mungkin sama. Misalnya modul `Inventory`, `Payment`, dan `Configuration` dapat memiliki fungsi dengan nama serupa tanpa berbenturan.

### **Contoh penggunaan: inventaris dan pembayaran**

```pawn
namespace Inventory {
    const MAX_STOCK = 1000;

    stock IsAvailable(stock: int): bool {
        return stock > 0;
    }

    stock CalculateRemaining(current: int, sold: int): int {
        return current - sold;
    }
}

namespace Payment {
    const TAX_RATE = 0.11;

    stock CalculateTax(subtotal: float): float {
        return subtotal * TAX_RATE;
    }
}

main() {
    new available: bool = Inventory::IsAvailable(25);
    new remaining: int = Inventory::CalculateRemaining(25, 4);
    new tax: float = Payment::CalculateTax(200000.0);

    assert(available == true);
    assert(remaining == 21);
    assert(tax == 22000.0);
}
```

### **Perbandingan dengan organisasi library Pawn**

Pada proyek Pawn Klasik, programmer umumnya mengelompokkan kode melalui file include, prefix nama fungsi, dan konvensi penamaan. YSI dan library besar lain juga membagi fitur ke modul/include. Cara tersebut membantu organisasi proyek, tetapi pengelompokan file tidak otomatis membentuk namespace pada bahasa.

Pawn yang Sudah Dimodifikasi menyediakan ruang nama yang dikenali compiler:

```pawn
Inventory::CalculateRemaining(25, 4);
Payment::CalculateTax(200000.0);
```

### **Manfaat**

- Mengurangi benturan nama antar-modul.
- Membuat struktur kode lebih terorganisasi.
- Mempermudah pemisahan tanggung jawab.
- Membantu proyek besar mempertahankan konsistensi penamaan.
- Mengurangi ketergantungan pada nama global.

## **6. Dynamic Slice**

### **Penjelasan**

Slice merupakan tampilan berukuran dinamis terhadap rangkaian elemen. Berbeda dari array berukuran tetap, panjang slice dapat berubah ketika elemen ditambahkan.

Sintaks dan operasi yang terlihat pada implementasi mencakup:

| Sintaks / fungsi       | Kegunaan                                            |
| ---------------------- | --------------------------------------------------- |
| `[]`                   | Deklarasi slice                                     |
| `[]{...}`              | Literal slice                                       |
| `make([]T, len)`       | Membuat slice dengan panjang tertentu               |
| `make([]T, len, cap)`  | Membuat slice dengan panjang dan kapasitas tertentu |
| `append(slice, value)` | Menambahkan elemen                                  |
| `len(slice)`           | Mengambil panjang                                   |
| `cap(slice)`           | Mengambil kapasitas                                 |
| `copy(dst, src)`       | Menyalin elemen                                     |
| `slice[start:end]`     | Membuat sub-slice                                   |

Sub-slice pada implementasi yang diperiksa berbagi backing storage dengan slice asal. Perubahan elemen melalui sub-slice dapat terlihat pada slice asal.

### **Kegunaan**

Dynamic slice cocok untuk daftar yang jumlah elemennya tidak diketahui sejak awal, seperti daftar transaksi, hasil pencarian, antrean pekerjaan, atau data yang dikumpulkan selama program berjalan.

### **Contoh penggunaan: daftar transaksi**

```pawn
main() {
    new []transactions = []{120000, 75000, 250000};

    transactions = append(transactions, 50000);
    transactions = append(transactions, 90000);

    new total = 0;

    for (new i = 0; i < len(transactions); i++) {
        total += transactions[i];
    }

    assert(len(transactions) == 5);
    assert(total == 585000);
}
```

### **Contoh penggunaan: kapasitas dan sub-slice**

```pawn
main() {
    new []values = make([]int, 3, 8);

    values[0] = 10;
    values[1] = 20;
    values[2] = 30;

    new []middle = values[1:3];
    middle[0] = 99;

    // Sub-slice berbagi backing storage dengan values.
    assert(values[1] == 99);
    assert(len(values) == 3);
    assert(cap(values) == 8);
}
```

### **Perbandingan dengan PawnPlus dan YSI**

PawnPlus menyediakan koleksi dinamis seperti list, linked list, map, dan iterator. YSI juga menyediakan struktur data seperti `y_iterate`, `y_hashmap`, dan `y_jaggedarray`.

Struktur-struktur tersebut menyelesaikan kebutuhan koleksi dengan API library/plugin. Dynamic Slice Pawn yang Sudah Dimodifikasi menawarkan abstraksi sequence pada sintaks bahasa: programmer dapat memakai `append`, `len`, `cap`, dan slicing `[start:end]` secara langsung.

Slice tidak otomatis menggantikan map, linked list, atau seluruh struktur data PawnPlus/YSI. Slice paling tepat dipahami sebagai sequence dinamis dengan backing storage.

### **Manfaat**

- Ukuran koleksi tidak harus ditentukan secara final sejak awal.
- Elemen dapat ditambahkan melalui `append`.
- `len` dan `cap` menyediakan informasi panjang dan kapasitas.
- Sub-slicing memudahkan pemrosesan sebagian data.
- Slice dapat digunakan sebagai parameter dan nilai kembalian fungsi.

## **7. Ownership, Borrowing, dan Deterministic Destruction**

### **Penjelasan**

Ownership menyatakan siapa yang bertanggung jawab atas sebuah resource. Pawn yang Sudah Dimodifikasi menambahkan pemeriksaan ownership pada waktu kompilasi untuk kode modern yang menggunakan anotasi ownership.

Mode utama:

- `<owned>`: variabel memiliki resource dan bertanggung jawab atas masa hidupnya.
- `<borrowed>`: variabel meminjam resource milik owner lain.
- `<borrowed, const>`: peminjaman untuk akses baca.
- `<borrowed, mut>`: peminjaman yang mengizinkan perubahan secara eksklusif.

Operasi penting:

- `move(value)` memindahkan kepemilikan. Setelah dipindahkan, variabel sumber tidak boleh digunakan sebagai owner aktif.
- `clone(value)` membuat salinan resource. Implementasi yang diperiksa mendukung clone untuk `json` dan `string`.
- `&mut value` membuat mutable borrow.
- `delete value` menghancurkan resource owned secara eksplisit.
- **Scope `<owned>` vs `<borrowed>`:**
  - Variabel lokal non-`static` `<owned>` mendapatkan **cleanup deterministik** (memanggil destructor dan membebaskan memori dalam urutan terbalik) secara otomatis ketika scope berakhir.
  - Variabel `<owned>` **tidak wajib berada di local scope** — boleh dideklarasikan sebagai variabel **global** maupun **`static`**. Resource global/`static` `<owned>` tidak dihancurkan saat fungsi atau block berakhir, melainkan tetap hidup antar-pemanggilan fungsi sampai di-`delete` atau di-`move()` secara eksplisit.
  - **Hanya `<borrowed>` yang wajib terikat pada scope:** deklarasi `<borrowed>` sebagai variabel global atau `static` ditolak saat kompilasi (`error 313`), pengembalian `<borrowed>` dari fungsi ditolak (`error 320`), dan borrow tidak boleh melampaui masa hidup pemiliknya (`error 306`).

Compiler memeriksa kondisi seperti penggunaan setelah move, konflik peminjaman mutable, penghapusan resource yang sedang dipinjam, dan reference yang keluar dari scope pemiliknya dengan rentang kode diagnostik khusus ownership (**`error 300..325`**).

### **Kegunaan**

Ownership berguna ketika program mengelola resource dinamis yang memiliki masa hidup dan memerlukan pembersihan. Sistem ini membantu menentukan kapan resource dimiliki, dipinjam, dipindahkan, atau dihancurkan.

### **Contoh penggunaan: pemindahan kepemilikan laporan**

```pawn
class Report {
    title: string;

    constructor(title: string) {
        this.title = title;
    }

    GetTitle(): string {
        return this.title;
    }
}

stock CreateReport(title: string): Report<owned> {
    new report: Report<owned> = new Report(title);
    return move(report);
}

stock ReadReport(report: Report<borrowed, const>): string {
    return report.GetTitle();
}

stock ArchiveReport(report: Report<owned>): string {
    new title: string = report.GetTitle();
    return title;
}

main() {
    new source: Report<owned> = CreateReport("Laporan Penjualan");

    // Borrow untuk membaca tanpa mengambil ownership.
    new title: string = ReadReport(source);
    assert(title == "Laporan Penjualan");

    // Ownership dipindahkan ke ArchiveReport.
    new archivedTitle: string = ArchiveReport(move(source));
    assert(archivedTitle == "Laporan Penjualan");

    // source tidak boleh digunakan lagi sebagai owner setelah move.
}
```

### **Contoh penggunaan: shared dan mutable borrow**

```pawn
class InventoryItem {
    quantity: int;

    constructor(quantity: int) {
        this.quantity = quantity;
    }

    GetQuantity(): int {
        return this.quantity;
    }
}

main() {
    new item: InventoryItem<owned> = new InventoryItem(10);

    {
        new readOnly: InventoryItem<borrowed, const> = item;
        assert(readOnly.GetQuantity() == 10);
    }

    {
        new editable: InventoryItem<borrowed, mut> = &mut item;
        editable.quantity = 15;
    }

    // Setelah mutable borrow berakhir, owner dapat digunakan kembali.
    assert(item.GetQuantity() == 15);
}
```

### **Contoh penggunaan: global `<owned>` dan local deterministic cleanup**

```pawn
new g_activeItem: InventoryItem<owned>;                    // Valid: owned global
new g_config: json<owned> = { currency: "IDR", tax: 11 };  // Valid: owned JSON global
// new g_badRef: InventoryItem<borrowed>;                  // Error 313: borrowed tidak boleh global

stock InitializeStore() {
    g_activeItem = new InventoryItem(100);
    {
        new localTemp: InventoryItem<owned> = new InventoryItem(5);
        new ref: InventoryItem<borrowed> = g_activeItem;
        assert(ref.GetQuantity() == 100);
        assert(localTemp.GetQuantity() == 5);
    } // localTemp otomatis di-destroy di sini; g_activeItem tetap hidup
}

stock ShutdownStore() {
    assert(g_activeItem.GetQuantity() == 100);
    delete g_activeItem; // Cleanup eksplisit untuk global owned
}
```

### **Perbandingan dengan PawnPlus dan pola manual**

PawnPlus menggunakan garbage collector untuk beberapa jenis objek seperti string, variant, iterator, dan handle. Pendekatan tersebut mengelola reclamation resource saat runtime. Pawn yang Sudah Dimodifikasi mengambil pendekatan berbeda: ownership/borrowing bersifat opt-in dan compiler berusaha menolak pola penggunaan resource yang tidak valid sebelum program dijalankan.

Pada Pawn Klasik, programmer umumnya mengelola lifetime melalui konvensi, fungsi cleanup, atau mekanisme library/plugin. Model tersebut tetap dapat digunakan, tetapi tidak memberikan pemeriksaan ownership compile-time yang sama.

### **Manfaat**

- Mengurangi risiko penggunaan resource setelah ownership dipindahkan.
- Mendeteksi konflik peminjaman sebelum program dijalankan.
- Membantu mencegah penghapusan resource ketika masih dipinjam.
- Mengurangi kebutuhan cleanup manual di setiap jalur eksekusi.
- Cleanup deterministik membuat waktu penghancuran resource lebih dapat diprediksi.
- Pemeriksaan ownership dilakukan compiler tanpa membutuhkan runtime borrow counter.

### **Catatan**

Ownership bersifat opt-in; kode Pawn Klasik tidak otomatis terkena pemeriksaan ownership. Pada implementasi yang diperiksa, ownership annotation pada field class belum didukung. `clone()` juga belum universal dan hanya didefinisikan untuk `json` dan `string`. Pemanggilan native function yang menerima resource managed by-reference membutuhkan kontrak ownership.

## **8. Nested Inline Function dan Scope Capture**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi mendukung deklarasi `__inline` di dalam fungsi lain. Fungsi inline bersarang dapat mengakses variabel dari scope fungsi induknya (scope capture), termasuk membaca dan mengubah variabel tersebut.

Test fixture yang tersedia juga mencakup nested inline dan rekursi inline.

### **Kegunaan**

Fitur ini berguna untuk membuat helper kecil yang hanya relevan di dalam satu fungsi, tanpa menambahkan fungsi global baru. Scope capture memungkinkan helper bekerja langsung dengan variabel lokal milik fungsi induk.

### **Contoh penggunaan: validasi nilai transaksi**

```pawn
main() {
    new minimum = 10000;
    new maximum = 1000000;
    new accepted = 0;

    __inline IsValid(value) {
        return value >= minimum && value <= maximum;
    }

    __inline Process(value) {
        if (IsValid(value)) {
            accepted++;
        }
    }

    Process(25000);
    Process(5000);
    Process(75000);
    Process(1500000);

    assert(accepted == 2);
}
```

### **Perbandingan dengan YSI y_inline**

YSI menyediakan `y_inline` sebagai pendekatan library/include untuk inline callback dan pengelolaan konteks pemanggilan. Fungsinya beririsan pada kebutuhan membuat helper atau callback lokal, tetapi mekanismenya tidak identik dengan nested function Pawn yang Sudah Dimodifikasi yang memiliki scope capture terhadap variabel fungsi induk.

Karena API dan pola pemakaian `y_inline` bergantung pada konteks callback, dokumentasi ini tidak menyajikan sintaks library rekaan sebagai padanan langsung.

### **Manfaat**

- Helper kecil dapat didefinisikan dekat dengan tempat penggunaannya.
- Mengurangi fungsi global yang hanya digunakan di satu lokasi.
- Scope capture mengurangi kebutuhan mengirim banyak parameter.
- Cocok untuk validasi, kalkulasi, dan transformasi data lokal.

## **9. Modern Compiler Diagnostics**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi memiliki komponen diagnostik untuk menyajikan error dan informasi kompilasi dengan konteks yang lebih kaya.

Dukungan yang terlihat pada source mencakup:

- Source manager untuk informasi file dan baris.
- Diagnostic note untuk konteks tambahan.
- Informasi lokasi sumber.
- Mode diagnostik modern.
- Mode output JSON.
- Ringkasan jumlah error dan warning.
- Informasi durasi kompilasi dan status cache.

### **Kegunaan**

Diagnostik membantu programmer menemukan sumber kesalahan dan memahami alasan compiler menolak kode. Output JSON juga dapat digunakan untuk integrasi dengan editor, IDE, language server, atau pipeline otomatis.

### **Contoh penggunaan: kesalahan tipe**

```pawn
stock SetQuantity(quantity: int) {
    // ...
}

main() {
    SetQuantity("ten");
}
```

Compiler dapat melaporkan bahwa parameter bertipe `int` menerima nilai `string`.

### **Contoh bentuk output terstruktur**

Berikut ilustrasi konseptual informasi diagnostik, bukan jaminan skema JSON final untuk setiap versi compiler.

```json
{
    "severity": "error",
    "code": 94,
    "message": "type mismatch: expected \"int\", but found \"string\"",
    "file": "invoice.pwn",
    "line": 6
}
```

### **Perbandingan dengan tooling Pawn**

Compiler Pawn Klasik sudah memiliki sistem error dan warning. Editor atau tool eksternal dapat mengonsumsi output compiler untuk membantu navigasi error. Pawn yang Sudah Dimodifikasi memperluas sisi compiler dengan informasi source, notes, format diagnostik modern/JSON, serta ringkasan build dan cache. Ini merupakan kemampuan toolchain, bukan fungsi runtime yang dipanggil dari script.

### **Manfaat**

- Mempercepat proses debugging.
- Membantu pengguna memahami lokasi dan jenis kesalahan.
- Memungkinkan integrasi dengan tooling eksternal melalui output terstruktur.
- Ringkasan kompilasi memudahkan pemantauan proses build.
- Diagnostic note dapat memberikan konteks tambahan untuk suatu masalah.

## **10. Compiler Cache dan Precompiled State**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi menyediakan mekanisme cache compiler melalui `#pragma cache_point`. Source implementasi menunjukkan penyimpanan snapshot state compiler dan aliran hasil preprocessing ke direktori `.pawn-cache/` dalam file `.pch`.

State yang diserialisasi mencakup sejumlah struktur internal compiler, seperti tabel simbol global, substitution, alias, tag, library, state/automaton, debug string, literal queue, scalar, dan stream hasil preprocessing.

### **Kegunaan**

Cache dapat membantu mengurangi pekerjaan kompilasi ulang pada bagian proyek yang tidak berubah, terutama proyek dengan proses preprocessing dan deklarasi yang besar.

### **Contoh penggunaan**

```pawn
#include <console>

#define APP_VERSION "1.0.0"

stock GetApplicationVersion(): string {
    return APP_VERSION;
}

#pragma cache_point

main() {
    new version: string = GetApplicationVersion();
    printf("Application version: %s\n", version);
}
```

`#pragma cache_point` menandai titik yang dapat digunakan compiler untuk menyimpan state. Efektivitas cache bergantung pada mekanisme invalidasi dan perubahan input; pragma ini bukan jaminan bahwa setiap build berikutnya pasti lebih cepat.

### **Perbandingan dengan tooling build**

Library Pawn biasanya berfokus pada kemampuan yang digunakan oleh script saat runtime. Compiler cache berada pada sisi toolchain, sehingga tidak memiliki padanan langsung berupa fungsi include yang dipanggil oleh program Pawn. Build system eksternal dapat meng-cache artefak atau hasil build, tetapi itu berbeda dari snapshot state internal compiler Pawn yang Sudah Dimodifikasi.

### **Manfaat**

- Berpotensi mengurangi pekerjaan compiler yang berulang.
- Berguna pada proyek besar dengan bagian preprocessing yang stabil.
- Menyediakan fondasi untuk incremental compilation.
- Status cache dapat ditampilkan dalam ringkasan diagnostik atau build.

## **11. Built-in File I/O (`readFile` dan `writeFile`)**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi menyediakan operasi baca/tulis file bawaan bahasa melalui `readFile(path)` dan `writeFile(path, content)` tanpa perlu `#include <file>` atau library/plugin eksternal.

- **`readFile(path)`** membaca seluruh isi file menjadi `string` dinamis (mengembalikan `""` jika file tidak ditemukan).
  - **Auto-parse JSON & `.env` menjadi object:** jika hasil `readFile(...)` langsung disimpan ke variabel bertipe `json` (termasuk `json<owned>`), dikembalikan dari fungsi bertipe `: json`, atau dikirim ke parameter `: json`, compiler otomatis mem-parse isi file:
    - File JSON (`{...}` / `[...]`) di-parse menjadi object/array `json`.
    - File `.env` (`KEY=VALUE`, mendukung komentar `#`, prefix `export `, string kutip `"..."`/`'...'`, serta nilai `int`, `float`, `bool`, `null`) otomatis di-parse menjadi object `json` sehingga bisa diakses langsung via dot operator (`env.PORT`, `env.APP_ENV`, `env["DB_HOST"]`).
  - **Teks bebas (`.txt`, `.ini`, `.csv`, atau `.env` mentah):** jika disimpan ke `string` atau `any`, hasil tetap berupa string mentah apa adanya.
- **`writeFile(path, content)`** menulis konten ke file dan mengembalikan `bool` (`true` jika berhasil, `false` jika gagal membuka file):
  - Menerima `json` (otomatis di-serialize melalui `json_stringify`), `string`, string literal / array karakter, maupun nilai primitif (`int`, `float`, `bool`).
- Di balik layar, runtime compiler memanfaatkan native standar AMX/SA-MP (`fopen`, `fread`, `fwrite`, `fclose`) melalui alias internal agar 100% kompatibel dengan SA-MP, open.mp, maupun AMX standar tanpa bentrok simbol dengan `<file>` / `<a_samp>`.

### **Contoh penggunaan: JSON, `.env`, dan `.txt`**

```pawn
main() {
    // 1. Menulis dan membaca file JSON secara langsung
    new payload: json = {
        app: "InventoryService",
        port: 8080,
        debug: true
    };
    writeFile("data.json", payload);

    new jsonData: json = readFile("data.json");
    new appName: string = jsonData.app;
    new port: int = jsonData.port;
    assert(appName == "InventoryService");
    assert(port == 8080);

    // 2. Membaca file .env otomatis menjadi object
    writeFile(".env", "# Konfigurasi\nAPP_ENV=production\nPORT=8080\nDEBUG=true\n");
    new env: json = readFile(".env");
    new mode: string = env.APP_ENV;
    new envPort: int = env.PORT;
    new isDebug: bool = env.DEBUG;
    assert(mode == "production");
    assert(envPort == 8080);
    assert(isDebug == true);

    // 3. Membaca file teks biasa (.txt) sebagai string mentah
    writeFile("notes.txt", "Catatan harian");
    new notes: string = readFile("notes.txt");
}
```

### **Manfaat**

- Tidak bergantung pada library/plugin eksternal atau boilerplate `fopen`/`fread`/`fclose` manual.
- Bekerja langsung untuk file `.json`, `.env`, `.txt`, `.cfg`, dan format teks lainnya.
- Terintegrasi langsung dengan tipe `json`, `string`, `any`, dan `<owned>`.

## **12. Async / Await dan Tipe `Task`**

### **Penjelasan**

Pawn yang Sudah Dimodifikasi mendukung modifier `async`, operator prefix `await`, tipe strict `Task`, serta **`delay(ms)`** dengan **VM-level stackful coroutine scheduler dan event loop** (pada `amxrun` dan `pawnruns`) tanpa menambah opcode VM baru (tetap kompatibel dengan AMX File Version 8).

- **Fungsi & method `async`:** modifier `async` dapat ditempatkan pada fungsi biasa (`async FetchSubtotal(id: int): int`), `async stock`, `async public`, `async static`, `async forward`, maupun method di dalam `class`.
  - Memanggil fungsi `async` menjalankan coroutine pada stack terisolasi di VM (`__vm_async_spawn`) dan langsung mengembalikan handle `Task` yang menyimpan metadata tipe dalamnya (*inner type*).
  - Jika fungsi `async` menemui `await` pada `Task` yang masih *pending* (mis. `await delay(100)`), VM otomatis men-**suspend** stack & register coroutine tersebut, mengembalikan `Task` berstatus *pending* ke pemanggil agar coroutine lain dapat berjalan bersamaan (*concurrent*), lalu men-**resume** tepat di instruksi setelah `await` ketika hasilnya siap.
- **Operator `await <expr>`:** membongkar nilai hasil dari `Task` sekaligus memulihkan tipe strict aslinya (`int`, `float`, `bool`, `string`, `json`, `Class`, atau `any`).
  - Jika `Task` masih *pending*, coroutine pemanggil di-suspend dan dijadwalkan ulang oleh event loop VM begitu `Task` selesai.
  - Lupa memakai `await` ketika meng-assign hasil fungsi `async` ke variabel bertipe strict (misalnya `new total: int = FetchSubtotal(5);`) langsung ditolak saat kompilasi dengan `error 094: type mismatch: expected "int", but found "Task"`.
  - `await` memiliki prioritas unary prefix sehingga dapat dirangkai langsung dalam ekspresi seperti `await FetchSubtotal(1) + await FetchSubtotal(2)`.
- **Kontekstual (aman untuk kode lama):** `async`, `await`, dan `delay` diperlakukan sebagai keyword kontekstual; kode Pawn Klasik yang mendefinisikan variabel atau fungsi dengan nama tersebut tetap valid. Script yang tidak menggunakan `async`/`await`/`Task`/`delay` tidak menyertakan native async sehingga tetap 100% kompatibel dengan host AMX standar.

### **Helper Built-in `Task` & Timer**

| Fungsi                  | Return   | Kegunaan                                                                 |
| ----------------------- | -------- | ------------------------------------------------------------------------ |
| `delay(ms)`             | `Task`   | Membuat `Task` yang selesai setelah `ms` milidetik (non-blocking)        |
| `readFileAsync(path)`   | `Task`   | Membaca file di background thread OS tanpa memblokir event loop (`string`) |
| `writeFileAsync(path, content)` | `Task` | Menulis file di background thread OS (`bool`, auto-stringify untuk `json`) |
| `task_new()`            | `Task`   | Membuat `Task` baru berstatus *pending* (mis. untuk diselesaikan nanti)  |
| `task_resolved(val)`    | `Task`   | Membuat `Task` yang langsung berstatus *resolved* dengan nilai `val`     |
| `task_resolve(t, val)`  | `bool`   | Menyelesaikan `Task` *pending* dengan `val` dan membangunkan waiter-nya  |
| `task_reject(t, msg)`   | `bool`   | Menolak `Task` *pending* dengan pesan error `string`                     |
| `task_is_done(t)`       | `bool`   | Mengembalikan `true` jika `Task` sudah *resolved* atau *rejected*        |
| `task_is_ok(t)`         | `bool`   | Mengembalikan `true` hanya jika `Task` berstatus *resolved*              |
| `task_error(t)`         | `string` | Mengambil pesan error `string` dari `Task` yang ditolak                  |

### **Contoh penggunaan: ringkasan transaksi dan deferred task**

```pawn
class InvoiceService {
    taxRate: int = 11;

    async CalculateTotal(subtotal: int): int {
        return subtotal + (subtotal * this.taxRate) / 100;
    }
}

async FetchSubtotal(orderId: int): int {
    return orderId * 50000;
}

async FetchCustomer(orderId: int): string {
    return (orderId == 1) ? "Nadia" : "Guest";
}

async FetchSummary(orderId: int): json {
    new subtotal: int = await FetchSubtotal(orderId);
    new customer: string = await FetchCustomer(orderId);
    new summary: json = {
        orderId: orderId,
        customer: customer,
        subtotal: subtotal
    };
    return summary;
}

main() {
    // 1. Memanggil fungsi async dengan await
    new summary: json = await FetchSummary(1);
    new name: string = summary.customer;
    assert(name == "Nadia");

    // 2. Chaining await dalam ekspresi aritmetika
    new combined: int = await FetchSubtotal(1) + await FetchSubtotal(2);
    assert(combined == 150000);

    // 3. Method async di dalam class
    new svc: InvoiceService = new InvoiceService();
    new grandTotal: int = await svc.CalculateTotal(100000);
    assert(grandTotal == 111000);

    // 4. Deferred Task (pending -> resolved / rejected)
    new pending: Task = task_new();
    assert(task_is_done(pending) == false);
    assert(task_resolve(pending, 42) == true);
    assert(task_is_ok(pending) == true);
    new val: int = await pending;
    assert(val == 42);

    new failed: Task = task_new();
    task_reject(failed, "connection timeout");
    assert(task_is_ok(failed) == false);
    new err: string = task_error(failed);
    assert(err == "connection timeout");
}
```

### **Contoh penggunaan: eksekusi concurrent dan integrasi `SetTimer`**

```pawn
async Worker(id: int, waitMs: int): int {
    await delay(waitMs);
    return id * 100;
}

new g_pendingTask: Task;

forward OnTimerComplete();
public OnTimerComplete() {
    task_resolve(g_pendingTask, 777);
    return 1;
}

main() {
    // 1. Dua coroutine berjalan bersamaan (Worker 2 selesai lebih dulu di 30ms)
    new w1: Task = Worker(1, 120);
    new w2: Task = Worker(2, 30);
    new r1: int = await w1;
    new r2: int = await w2;
    assert(r1 == 100 && r2 == 200);

    // 2. Unified Event Loop (amxrun): SetTimer membangunkan coroutine yang sedang await
    g_pendingTask = task_new();
    SetTimer("OnTimerComplete", 40, false);
    new timerVal: int = await g_pendingTask;
    assert(timerVal == 777);
}
```

### **Catatan desain**

Suspend/resume coroutine bekerja pada VM yang mengaktifkan modul `amxasync` (`amxrun` dan `pawnruns`) dengan mekanisme snapshot stack/register AMX (`AMX_ERR_SLEEP` + `AMX_EXEC_CONT` + `AMX_EXEC_ADDR`) dan event loop kooperatif. Pada `amxrun`, event loop `amx_AsyncRun` disatukan dengan `SetTimer` / `SetTimerEx` (`compat_tick_timers`) sehingga callback timer dapat langsung memanggil `task_resolve` untuk membangunkan coroutine yang tersuspend. Seluruh variabel lokal, pointer `this`, loop, maupun nested call tetap utuh selama coroutine di-suspend. Script yang tidak menggunakan fitur `async`/`await`/`Task`/`delay` tidak menyertakan native `__vm_*` sehingga tetap berjalan normal di host AMX standar tanpa perubahan.

### **Manfaat**

- Menandai kontrak operasi asinkron secara eksplisit pada level tipe (`Task`).
- Mencegah kelalaian lupa `await` saat kompilasi (`error 094`).
- Tetap 100% kompatibel dengan VM AMX standar tanpa perlu plugin atau perubahan opcode.

### **Dual-Target Kompilasi: Zero-Plugin (`-V-`, Default) vs VM-Native (`-V+`)**

Agar hasil kompilasi `.amx` dapat langsung dijalankan di **`omp-server`** dan **`samp-server`** standar **tanpa plugin tambahan** sekaligus tetap mendukung akselerasi VM C penuh di **`amxrun`** / **`pawnruns`**, `pawncc` menyediakan opsi target runtime `-V`:

| Mode CLI | Status | Target Host | Native Kustom | Perilaku Runtime |
| --- | --- | --- | --- | --- |
| **`-V-`** (tanpa flag) | **Default** | `omp-server`, `samp-server`, `amxrun`, `pawnruns` | **0 native kustom** (hanya native standar AMX/SA-MP) | Seluruh runtime (`string`, `slice`, `json`/`.env`, OOP `virtual`/`interface`, `Task`/`async`/`await`, `readFile`/`writeFile`) di-emit sebagai bytecode **pure-Pawn** self-contained. Tidak memerlukan plugin apa pun di server. |
| **`-V+`** | Opt-in | `amxrun`, `pawnruns` | `__rt_*`, `__str_*`, `__slice_*`, `__json_*`, `__oop_*`, `__vm_*` | Mengaktifkan seluruh 5 peningkatan VM C native (VMHeap `malloc`/`free`, C JSON engine, C string/slice, stackful coroutine + `delay(ms)` + background-thread async file I/O, O(1) VTable) untuk ukuran `.amx` jauh lebih kecil dan performa maksimal. |

Contoh pemakaian:

```bash
# 1. Default (-V-): langsung jalan di omp-server / samp-server tanpa plugin
pawncc gamemodes/index.pwn -O1

# 2. Mode VM-Native (-V+): akselerasi C penuh untuk amxrun / pawnruns
pawncc -V+ -O1 script.pwn
amxrun script.amx
```

> **Catatan:** Pada mode default (`-V-`), sintaks `async`/`await`, `Task`, `delay(ms)`, `readFileAsync`, dan `writeFileAsync` tetap terkompilasi dan berjalan tanpa error native yang belum terdaftar di `omp-server`/`samp-server`, tetapi eksekusinya berjalan secara sinkron (*eager*) karena VM standar SA-MP/open.mp tidak memiliki scheduler coroutine. Untuk konkurensi coroutine non-blocking penuh, gunakan `-V+` bersama `amxrun` atau `pawnruns`.

> **Peringatan Troubleshooting (`Function not registered: __vm_*` / `__json_*` di `omp-server` atau `samp-server`):**
> Jika server masih melaporkan error native tidak terdaftar padahal Anda tidak memakai flag `-V+`, periksa hal berikut:
> 1. **Pastikan `pawncc.exe` dan `pawnc.dll` yang dipakai benar-benar versi terbaru** (salin keduanya bersamaan — jangan hanya `pawncc.exe` saja).
> 2. **Periksa `PATH` sistem dan `.vscode/tasks.json`:** perintah `"command": "pawncc"` tanpa path di `tasks.json` dapat diam-diam mengeksekusi binary `pawncc.exe` lama dari folder server lain yang terdaftar di Windows `PATH` (cek dengan `where.exe pawncc`). Gunakan path eksplisit seperti `"command": "${workspaceFolder}/qawno/pawncc.exe"` agar build selalu memakai compiler milik proyek tersebut.
> 3. **Recompile ulang file `.amx`** setelah memperbarui binary compiler (hapus `.pawn-cache/` jika menggunakan `#pragma cache_point`).

### **Arsitektur 5 Peningkatan Level VM (`amxrun` & `pawnruns`)**

Seluruh 5 subsistem runtime modern kini berjalan langsung di level VM C (`amx.c`, `amxrt.c`, `amxjson.c`, `amxasync.c`) sambil tetap mempertahankan format file AMX v8:

1. **Dynamic VMHeap Allocator & Real `<owned>` Cleanup (`amxrt.c` + `amx.c`):** menggantikan array statis `__rt_heap[65536]` (~256 KB DATA) dengan blok heap C asli (`calloc`/`free` + *O(1) free-list*) yang diterjemahkan transparan pada `amx_GetAddr`, `OP_LOAD_I`, `OP_STOR_I`, dan `OP_LIDX` (`AMX_VMHEAP_TAG = 0x80000000`, hingga 16.383 blok aktif x 128 KB/blok). Destructor `<owned>` langsung membebaskan RAM host.
2. **Native C JSON & `.env` Engine (`amxjson.c`):** parser, serializer, clone, destroy, dan `.env` parser berjalan di C native dengan `malloc`/`realloc`/`free` serta *lazy hydration* otomatis untuk global JSON literal.
3. **Native C Dynamic `string` & `slice` (`amxrt.c`):** operasi concat, substring, compare, append, copy, dan clone memakai `memcpy`/`memcmp`/`memmove` C langsung dengan *bounds check* VM (`AMX_ERR_BOUNDS`).
4. **Unified Event Loop + Background-Thread Async File I/O (`amxasync.c` + `compat.c`):** `amx_AsyncRun` menyatukan coroutine `async/await`, `delay(ms)`, `SetTimer`/`SetTimerEx`, dan operasi file non-blocking `readFileAsync`/`writeFileAsync` berbasis OS thread (`CreateThread`/`pthread_create`).
5. **OOP O(1) Virtual Method Table (`__vm_vtable_set` / `__vm_vtable_call`):** dispatch `virtual`/`override`/`interface` tidak lagi men-generate rantai percabangan `if/else` di setiap call site, melainkan lookup tabel vtable O(1) di VM.

### **Bukti Performa dan Benchmark VM (`amxrun` Release, `-O1`)**

Pengukuran berikut dijalankan langsung menggunakan `pawncc.exe -O1` dan `amxrun.exe -v` (Windows 11 64-bit, Intel Core i7-11800H):

| Skenario Pengujian | Sebelum (Pure-Pawn / Sekuensial) | Sesudah (Full VM-Native) | Peningkatan |
| --- | --- | --- | --- |
| Segmen kode `json_basic.amx` (`-O1`) | `39,152 B` | **`10,364 B`** | **-73,5% ukuran kode** |
| Segmen DATA `json_basic.amx` (`-O1`) | `265,424 B` | **`2,968 B`** | **-98,9% ukuran DATA** |
| Total memori AMX (`stp`) `json_basic.amx` | `321,080 B` | **`30,472 B`** | **-90,5% footprint RAM** |
| Waktu eksekusi `json_basic.amx` (`amxrun -v`) | `0.006 s` | **`0.001 s`** | **~6x lebih cepat** |
| 50.000 iterasi `json_stringify` -> `string<owned>` (4,05 juta char) | Gagal (habis `__rt_heap` di ~700 iter) | **`125 ms`** (~400.000/dtk) | **Zero-leak & bebas batas statis** |
| 50.000 iterasi `string` concat + `==` + `<owned>` free | Gagal (habis `__rt_heap`) | **`31 ms`** (~1,61 juta/dtk) | **C `memcpy`/`memcmp` native** |
| 10.000 `append` pada `[]int` slice (`len=10000`) | Loop P-Code per sel | **`< 1 ms`** (`0 ms`) | **Pertumbuhan dinamis C native** |
| 100.000 panggilan interface `virtual` (O(1) VTable) | Rantai branch `if/else` | **`16 ms`** (~6,25 juta call/dtk) | **O(1) dispatch konstan** |
| 5 worker `async` x `100 ms` + `writeFileAsync` & `readFileAsync` | `> 500 ms` (sekuensial + blocking I/O) | **`125 ms`** (`sum=150`) | **~4x lebih cepat (concurrent + non-blocking I/O)** |
| Unified Event Loop (`SetTimer` 40 ms + `await task_new()`) | Terpisah | **`58 ms`** (`val=777`) | **Wakeup instan dari timer** |
| Suite regresi `ctest -C Release` | 56/56 lulus | **58/58 lulus** (`11,68 s`) | **100% lulus, 0 regresi** |

Cuplikan benchmark yang digunakan untuk menghasilkan angka di atas:

```pawn
async Worker(id: int, ms: int): int {
    await delay(ms);
    return id * 10;
}

main() {
    // 50.000 iterasi JSON parse + read + mutate + owned C free
    new t0 = GetTickCount();
    new total = 0;
    for (new i = 0; i < 50000; i++) {
        new doc: json<owned> = json_parse(
            "{\"order\":101,\"customer\":{\"name\":\"Nadia\",\"tier\":3},\"items\":[10,20,30],\"paid\":true}"
        );
        new tier: int = doc.customer.tier;
        new item2: int = doc.items[2];
        doc.paid = false;
        total += tier + item2;
    }
    printf("BENCH_JSON_PARSE: 50000 iters in %d ms (checksum=%d)\n", GetTickCount() - t0, total);

    // 5 worker concurrent x 100ms delay (sekuensial = 500ms)
    new t2 = GetTickCount();
    new w1: Task = Worker(1, 100);
    new w2: Task = Worker(2, 100);
    new w3: Task = Worker(3, 100);
    new w4: Task = Worker(4, 100);
    new w5: Task = Worker(5, 100);
    new sum: int = (await w1) + (await w2) + (await w3) + (await w4) + (await w5);
    printf("BENCH_ASYNC: 5x100ms concurrent in %d ms (sum=%d)\n", GetTickCount() - t2, sum);
}
```

## **Kompatibilitas Pawn yang Sudah Dimodifikasi dengan Pawn Klasik**

Salah satu prinsip Pawn yang Sudah Dimodifikasi adalah fitur modern tidak harus memaksa seluruh proyek lama untuk ditulis ulang.

Deklarasi klasik tetap dapat digunakan:

```pawn
new counter = 0;

stock AddLegacy(a, b) {
    return a + b;
}
```

Kode baru dapat menggunakan deklarasi bertipe:

```pawn
new counter: int = 0;

stock AddModern(a: int, b: int): int {
    return a + b;
}
```

Kode modern dan gaya Pawn Klasik dapat digunakan berdampingan sesuai dukungan fitur masing-masing. Ownership secara khusus bersifat opt-in sehingga simbol legacy yang tidak menggunakan ownership annotation tidak dikenai pemeriksaan ownership atau cleanup otomatis dari sistem tersebut.

Pawn yang Sudah Dimodifikasi tetap berada dalam ekosistem Pawn: hasil kompilasi ditujukan untuk abstract machine/AMX yang sesuai. Fitur baru pada compiler tidak otomatis menggantikan native function yang disediakan server, host application, atau plugin. API database, jaringan, filesystem, dan API aplikasi tetap dapat disediakan oleh native function.

### **Istilah "native" dalam dokumen ini**

Istilah **fitur bawaan Pawn yang Sudah Dimodifikasi** di dokumen ini berarti fitur yang dikenali atau disediakan langsung oleh compiler/runtime Pawn yang Sudah Dimodifikasi sebagai bagian dari pengalaman bahasa—misalnya tipe `json`, class, dot operator, dan slice.

Istilah tersebut jangan disamakan dengan keyword `native` pada Pawn Klasik:

```pawn
native SomeFunction(...);
```

Dalam Pawn, `native` berarti fungsi yang implementasinya disediakan oleh host application atau plugin dan diekspos kepada script. Fitur bahasa Pawn yang Sudah Dimodifikasi tidak berarti seluruh API host/server dipindahkan ke compiler.

## **Referensi**

### **Dokumentasi Pawn dan ekosistem**

- [CompuPhase — The Pawn language](https://www.compuphase.com/pawn/): definisi Pawn sebagai embedded scripting language serta model compiler dan abstract machine.
- [CompuPhase — Pawn language and toolkit features](https://www.compuphase.com/pawn/pawnfeatures.htm): karakteristik desain, determinisme, array, tag, fungsi, dan integrasi abstract machine.
- [Pawn Language Guide — Data and declarations](https://github.com/daddyDOT/pawn-lang-md/blob/main/open.mp/pawn-lang/chapters/03-Data-and-declarations.md): cell, deklarasi variabel, array, dan tag.
- [Pawn Language Guide — Rationale](https://doc.eze.io/_media/ezeio2/pawn_language_guide.pdf): alasan desain Pawn, termasuk tidak tersedianya pointer umum, alokasi memori dinamis langsung, dan standard library yang komprehensif.
- [CompuPhase — The Pawn language](https://www.compuphase.com/pawn/): gambaran Pawn sebagai embedded scripting language, P-Code, abstract machine, dan prinsip desainnya.
- [CompuPhase — Pawn language and toolkit features](https://www.compuphase.com/pawn/pawnfeatures.htm): fitur bahasa Pawn Klasik, determinisme, pass-by-reference, default/named arguments, array, dan abstract machine.
- [Southclaws/pawn-json](https://github.com/Southclaws/pawn-json): library/plugin JSON untuk Pawn berbasis node.
- [pawn-json README — penggunaan dan contoh API](https://github.com/Southclaws/pawn-json/blob/master/README.md): pembuatan object/array dan pembacaan nilai JSON.
- [pawn-json json.inc — deklarasi API](https://github.com/Southclaws/pawn-json/blob/master/json.inc): fungsi `JSON_Object`, `JSON_GetObject`, `JSON_GetString`, `JSON_Set*`, dan operasi array.
- [IS4Code/PawnPlus](https://github.com/IS4Code/PawnPlus): plugin PawnPlus dengan string dinamis, list, linked list, map, iterator, tasks, reflection, dynamic structures, dan garbage collection untuk tipe tertentu.
- [pawn-lang/YSI-Includes](https://github.com/pawn-lang/YSI-Includes): koleksi include/library YSI.
- [YSI y_inline](https://github.com/pawn-lang/YSI-Includes/blob/5.x/YSI_Coding/y_inline.inc): implementasi library inline callback YSI.

## **Ringkasan Fitur**

| Fitur                 | Fokus utama                 | Manfaat utama                                  |
| --------------------- | --------------------------- | ---------------------------------------------- |
| Strict Type System    | Tipe eksplisit              | Mengurangi kesalahan tipe                      |
| OOP                   | Class dan object            | Encapsulation dan struktur program             |
| Dot Operator          | Akses member class dan JSON | Sintaks akses yang konsisten                   |
| JSON Native           | Engine JSON & `.env` VM-native | Parsing/stringify cepat, `malloc`/`free`, `.amx` ringkas |
| Namespace             | Ruang nama                  | Menghindari benturan nama                      |
| Dynamic Slice         | Koleksi dinamis             | Pengelolaan daftar fleksibel                   |
| Ownership & Borrowing | Masa hidup resource         | Pemeriksaan lifetime dan cleanup deterministik |
| Nested Inline         | Helper lokal                | Organisasi fungsi kecil                        |
| Modern Diagnostics    | Error dan warning           | Debugging dan integrasi tooling                |
| Compiler Cache        | Snapshot state compiler     | Potensi kompilasi ulang lebih efisien          |
| Built-in File I/O     | `readFile` & `writeFile`    | Baca/tulis JSON, `.env`, `.txt` tanpa library  |
| Async / Await & Task  | `async`, `await`, `delay`, `Task` | Coroutine VM suspend/resume & unified event loop |

Pawn yang Sudah Dimodifikasi memperluas pengalaman menulis Pawn dengan fitur bahasa modern, sambil tetap menyediakan jalur untuk mempertahankan kode dan pola kerja Pawn Klasik.
