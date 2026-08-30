# ESP32-S3 Spotify Masaüstü Kumandası

[![CI](https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/actions/workflows/ci.yml/badge.svg)](https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/actions/workflows/ci.yml)
[![Lisans: MIT](https://img.shields.io/badge/Lisans-MIT-blue.svg)](LICENSE)
[![Kart: ESP32-S3](https://img.shields.io/badge/kart-ESP32--S3%20N16R8-E7352C)](docs/wiring.md)
[![Ekran: SSD1306](https://img.shields.io/badge/ekran-SSD1306%20128x64-informational)](docs/wiring.md)
[![Gerekli: Spotify Premium](https://img.shields.io/badge/gerekli-Spotify%20Premium-1DB954)](#gereksinimler)
[![Durum: çalışıyor](https://img.shields.io/badge/durum-donanımda%20çalışıyor-brightgreen)](CHANGELOG.md)

Masanda duran, üç butonlu ve 0.96" OLED ekranlı küçük bir kutu:
**oynat/duraklat, sonraki şarkı, önceki şarkı** — ayrıca çalan şarkı, sanatçı,
cihaz, ses seviyesi ve canlı ilerleme çubuğu. **Wi-Fi üzerinden Spotify Web
API** ile konuşuyor.

v1.1.0'dan beri **albüm kapağını** da gösteriyor (1 bit'e dither'lanmış) ve
sözü olan şarkılarda **zaman damgalı sözleri** takip ediyor. Kapak Spotify'dan
geliyor; sözler gelmiyor — Web API'de hiçbir zaman lyrics uç noktası olmadı —
o yüzden sözler [lrclib.net](https://lrclib.net) üzerinden alınıyor: bedava,
API anahtarı istemiyor. Nesi çalışıyor, nerede çalışmıyor:
[Kapak ve sözler](#kapak-ve-sözler).

*English: [README.md](README.md)*

---

## Malzeme listesi

| Adet | Parça |
|------|-------|
| 1 | ESP32-S3-DevKitC-1 **N16R8** |
| 1 | 0.96" SSD1306 **128×64 I²C** OLED |
| 3 | Tact buton |

Tam bağlantı şeması ve N16R8'in pin tuzakları: **[docs/wiring.md](docs/wiring.md)**

Kısaca:

| Sinyal | GPIO |
|--------|------|
| OLED SDA | 9 |
| OLED SCL | 8 |
| OLED VCC | **3V3** (5 V değil!) |
| ⏮ Önceki | 5 |
| ⏯ Oynat/Duraklat | 6 |
| ⏭ Sonraki | 4 |

Butonların diğer bacağı doğrudan **GND**'ye gider. Firmware'de dahili pull-up
açık, yani harici direnç gerekmiyor.

---

## Neden Bluetooth değil?

İlk denediğim şey buydu ve **bu çipte çalışmıyor.** Bir daha sorulmasın diye
yazıyorum:

* Hem komutları hem de şarkı bilgisini taşıyan Bluetooth profili **AVRCP**'dir
  ve AVRCP bir **Bluetooth Classic (BR/EDR)** profilidir.
* **ESP32-S3'te Bluetooth Classic radyosu hiç yok — sadece BLE var.** (C3/C6/H2
  de aynı. BR/EDR sadece orijinal ESP32'de mevcut.) Yani AVRCP burada "zor"
  değil, **hiç yok**.
* **BLE HID** medya tuşları S3'te *çalışır* ve sana oynat/duraklat/ileri/geri
  verir. Ama HID **tek yönlü bir giriş protokolüdür** — karşı taraf sana hiçbir
  şey göndermez. Şarkı adının geleceği bir kanal yoktur, yani **OLED'de
  gösterecek hiçbir şey olmaz.**

Yani seçim şu: Bluetooth **ya da** ekran. İkisi birden olmuyor. Bu proje ekranı
tercih ediyor — bu da Wi-Fi + Spotify Web API demek.

> Sadece butonları istiyorsan ve ekran umurunda değilse, BLE-HID versiyonu
> gerçekten daha basit ve hiç hesap kurulumu istemez. Ama o ayrı bir proje olur
> ve *o an medya odağı hangi uygulamadaysa* onu kontrol eder, özellikle
> Spotify'ı değil.

---

## Gereksinimler

* **Spotify Premium.** Opsiyonel değil. `/me/player` komut uçları (play, pause,
  next, previous) her zaman Premium'a özeldi; ayrıca Şubat 2026'dan beri
  Development Mode uygulamasının **sahibinin** de aktif Premium aboneliği
  olması gerekiyor, yoksa uygulama çalışmayı durduruyor.
* Arduino IDE 2.x + Espressif **esp32 board paketi v3.x**
* Kütüphaneler (Library Manager'dan):
  * `ArduinoJson` — Benoit Blanchon — **v7.x**
  * `U8g2` — oliver
  * `TJpg_Decoder` — Bodmer — albüm kapağını çözmek için
* Bilgisayarında Python 3.8+ (sadece tek seferlik token adımı için)

---

## Kurulum

### 1. Spotify uygulaması oluştur

1. <https://developer.spotify.com/dashboard> → **Create app**
2. Redirect URI'yi **birebir** şöyle kaydet:

   ```
   http://127.0.0.1:8888/callback
   ```

   ⚠️ Spotify artık **`localhost` kabul etmiyor**, loopback IP olmak zorunda.
   En sık yapılan hata tam olarak bu.
3. *APIs used* kısmında **Web API**'yi işaretle.
4. **Client ID** ve **Client Secret**'ı kopyala.

### 2. Refresh token al (bir kere, bilgisayarda)

```bash
python tools/get_refresh_token.py
```

Tarayıcıyı açar, onay verirsin, sana üç tane `#define` satırı yazdırır.
ESP32 bu tarayıcı akışını **hiç çalıştırmaz** — sadece çıkan refresh token'ı
saklar ve saatlik access token'ı bitince tek bir `POST /api/token` atar.

### 3. Firmware'i yapılandır

Şablonu kopyala — yeni dosyanın adı `config.h` olacak ve aynı klasörde duracak:

```bash
cp SpotifyDeskController/config.example.h SpotifyDeskController/config.h
```

Sonra `SpotifyDeskController/config.h` dosyasını aç ve içindeki yer tutucuları
değiştir. Toplam beş değer var:

| `config.h` satırı | Neyle değiştireceksin | Nereden alacaksın |
|---|---|---|
| `#define WIFI_SSID` | Wi-Fi ağının adı | Telefonunda göründüğü gibi birebir. **2.4 GHz olmak zorunda** — ESP32-S3'te 5 GHz radyo yok. Büyük/küçük harf duyarlı. |
| `#define WIFI_PASSWORD` | Wi-Fi şifren | — |
| `#define SPOTIFY_CLIENT_ID` | 32 karakterlik hex dizi | Dashboard → uygulaman → *Settings* |
| `#define SPOTIFY_CLIENT_SECRET` | 32 karakterlik hex dizi | Aynı sayfa → *View client secret* |
| `#define SPOTIFY_REFRESH_TOKEN` | `AQ...` ile başlayan uzun dizi | 2. adımdaki script yazdırıyor |

Tırnak işaretlerini silme. Sadece **aralarındaki** yazı değişiyor:

```c
#define WIFI_SSID  "Agimin_Adi_2G"
                   ^^^^^^^^^^^^^^^ sadece burası
```

Altıncı değer olan `FOLD_UNICODE_TO_ASCII` bir kimlik bilgisi değil — Latin-Extended
bir fonta geçmediğin sürece `1` kalsın.

> **`config.h` gitignore'da ve öyle kalmalı.** Wi-Fi şifreni ve Spotify kimlik
> bilgilerini düz metin olarak tutuyor. Bilgisayarından hiç çıkmıyor.
> GitHub'a giden dosya `config.example.h` — yani içi boş şablon.
> İlk push'tan önce doğrula: `git check-ignore -v SpotifyDeskController/config.h`

### 4. Arduino IDE kart ayarları

| Ayar | Değer |
|------|-------|
| Board | **ESP32S3 Dev Module** |
| Flash Size | **16MB (128Mb)** |
| PSRAM | **OPI PSRAM** |
| Partition Scheme | *16M Flash (3MB APP/9.9MB FATFS)* |
| USB CDC On Boot | Enabled *(sadece native USB portundan yüklüyorsan)* |
| Upload Speed | 921600 |

`SpotifyDeskController/SpotifyDeskController.ino` dosyasını aç ve yükle.

> Kartta iki tane USB-C var. **UART** yazan porttan yüklemek her zaman çalışır;
> onu kullan.

### 5. İlk çalıştırma

Spotify'ı **herhangi bir** cihazda başlat — telefon, masaüstü uygulaması, web
player. Web API senin hesabının *aktif cihazını* kontrol eder; ESP32 bir
kumandadır, çalar değil. Hiçbir yerde bir şey çalmıyorsa ekran dürüstçe
`Spotify'i baslat` yazar.

---

## Kullanım

| Hareket | Sonuç |
|---------|-------|
| **⏮ / ⏭ çift dokun** | Önceki / sonraki şarkı |
| **⏮ / ⏭ basılı tut** | 10 saniyelik adımlarla geri / ileri sar |
| ⏮ / ⏭ tek dokun | Hiçbir şey. Ekran `cift dokun` yazar |
| ⏯ kısa bas | Oynat / duraklat |
| **⏯ basılı tutarken ⏮ / ⏭'ye dokun** | Sesi %5 azalt / artır |
| **⏯ ~0.5 sn basılı tut** | Kapak ↔ sözler arası geçiş, otomatik geçişi durdurur |
| **⏯ ~2.5 sn basılı tut** | Token + durum tam senkron (resync) |

Tek dokunuş **bilerek boş bırakıldı** ve çift dokunuşu anında yapan şey de bu:
geciktirilecek bir iş olmayınca 350 ms beklenecek bir şey de kalmıyor. Yalnız
bir dokunuşta ekran ipucu yazıyor, böylece buton bozuk mu diye düşünmüyorsun.

**Sarma otuz istek değil, bir istek gönderiyor.** Tuşu tuttuğun sürece hedef
yerelde kayıyor — ilerleme çubuğu, saat ve o anki söz satırı hedefi takip
ediyor, yani nereye düşeceğini görüyorsun — ve sarma isteği sen bıraktığında
tek seferde gidiyor. Her adımda göndermek saniyede üç bloklayan gidiş-dönüş
demekti; sarma kendi trafiğine takılırdı.

⏯'nin kendi üç işlevi var, o yüzden kararı **bıraktığında** veriyor: ne kadar
tuttuğuna göre. Sen tuşu basılı tutarken ekran hangisinin kurulu olduğunu
yazıyor — `BIRAK: SOZLER`, `BIRAK: KAPAK`, `BIRAK: SENKRON` — ve yanında
`PREV/NEXT: ses`, çünkü ⏯'yi tutmak diğer iki butonu ses kontrolüne çeviriyor.

Basılı tutma eşiği 500 ms. Ses değişince ekranda seviyeyi ve çubuğu gösteren
geçici bir kutu çıkar. Her Spotify Connect cihazı uzaktan ses kontrolünü kabul
etmez — telefonlar sık sık reddeder — ve API hayır dediğinde kutu sessizce
hiçbir şey yapmak yerine `bu cihazda ses kontrolu yok` yazar.

**Sağ üstteki yüzde, çalan cihazın ses seviyesidir** (API'den gelen
`device.volume_percent`) — pil ya da sinyal gücü değil.

Buton geri bildirimi **iyimser**: basar basmaz ikon değişir, 700 ms sonraki
sorgu bunu doğrular. API komutu reddederse ikon geri döner — ekran sana yalan
söylemez.

---

## Kapak ve sözler

### Ekran ne yapıyor

Şarkı değişince **kapak** çıkıyor ve **ilk söz satırı gelene kadar** duruyor,
sonra ekran **sözleri** takip etmeye başlıyor. İlk satırı 0:03'te giren bir
şarkıda kapak üç saniye duruyor; uzun enstrümantal girişi olan bir şarkıda ise
giriş boyunca duruyor. ⏯'ye basılı tutarak bu seçimi sen devralabilirsin;
devraldığın seçim bir sonraki şarkıya kadar geçerli. Sözü olmayan şarkılarda
ekran kapakta kalıyor — geçilecek bir şey yok, ve sorarsan ekran bunu söylüyor.

Geçiş anı duvar saatine göre değil **şarkının kaçıncı saniyesinde olduğuna**
göre ölçülüyor. Yani kutuyu şarkının ortasında açarsan doğrudan sözlere
geçiyor.

### Albüm kapağı

Spotify üç boyut veriyor; firmware en küçüğünü alıyor — **64×64 ve yaklaşık
2.5 KB**. Yani küçültülecek bir şey yok, Spotify zaten ihtiyacımız olan boyutu
veriyor. İndirme şarkı başına bir kez oluyor, her sorguda değil.

Asıl iş onu 1 bit'lik ekrana çevirmekte. Düz eşikleme çoğu kapağı okunmaz bir
lekeye çeviriyor, o yüzden **Atkinson dithering** kullanılıyor: kuantalama
hatasının sadece 6/8'ini komşu piksellere aktarıyor. Hatanın bir kısmını geride
bırakmak, geniş düz alanların gürültüyle dolmasını engelliyor — 48 piksellik
bir karede tanınabilir kapakla leke arasındaki fark tam olarak bu.

Kapak **64×64** çiziliyor — yani panelin tam yüksekliği, ortalanmış; bir kare
burada bundan büyük olamaz. Geriye 30 pikselik iki sütun kalıyor ve bunlar her
şeyle doldurulmak yerine anlamına göre bölündü: **solda neredesin** (ses,
oynat/duraklat, geçen ve toplam süre, ve en kenarda dikey ilerleme çubuğu),
**sağda ne çalıyor** (şarkı ve sanatçı, kayarak). Yan yazılar 4×6 fontla, aynı
anda yaklaşık yedi karakter — tam boy kapağın bedeli bu.

Sürekli maliyeti **512 bayt**. Gri tonlamalı ara bellek sadece çözme sırasında
ayrılıyor, hemen sonra bırakılıyor.

### Sözler

**Spotify'ın lyrics uç noktası yok** ve hiç olmadı. Ortalıkta "Spotify lyrics
API" diye dolaşan projeler, çalınmış bir oturum çerezi ile Spotify'ın
belgelenmemiş iç uçlarını çağırıyor: kullanım şartlarına aykırı, ve Spotify bir
şey değiştirdiği anda bozuluyor. Bu proje onu yapmıyor.

Onun yerine **[lrclib.net](https://lrclib.net)** sorgulanıyor — bedava, açık
kaynak, API anahtarı yok, hız sınırı yok. Önce tam eşleşme deneniyor, olmazsa
aramaya düşüyor; çünkü tam eşleşme albüm ve süreye bakıyor, Spotify'ın
verisiyle lrclib'inki de nadiren saniyesine kadar tutuyor.

Kapsama gerçek ama kısmi. 12 parçalık Türkçe + yabancı bir örneklemde ölçtüm:

| Sonuç | Adet |
|-------|------|
| Zaman damgalı söz | 8 |
| Sadece düz metin (zaman damgası yok, kullanılamaz) | 1 |
| Veritabanında hiç yok | 3 |

Yani kabaca **her üç şarkıdan birinde söz çıkmayacak**, dinlediğin müzik
İngilizce ana akımın dışındaysa daha da fazla. Bu veritabanının bir özelliği,
kod hatası değil; ekran boş bir pencere göstermek yerine kapağa dönüyor.

Cevap ayrıştırılmıyor, **soketten geldiği gibi taranıyor**. lrclib'in araması
yirmi sonuç dönebiliyor ve her biri sözün hem düz hem zamanlı kopyasını
taşıyor — yüzlerce kilobayt. Onu belleğe almak da, ArduinoJson'a ağaç
kurdurmak da, TLS açıkken ESP32'de boşta kalan bellekten fazlasını istiyor.

Taramanın ikinci faydası daha da önemli çıktı: **aradığını bulduğu anda
bağlantıyı kapatabiliyor.** Gerçek cevaplarla ölçüm:

| Parça | Tam cevap | Kapatana kadar inen |
|-------|-----------|---------------------|
| Duman — Her Şeyi Yak | 161 KB | 3 KB |
| Tarkan — Kuzu Kuzu | 187 KB | 3 KB |
| Radiohead — Creep | 116 KB | 2 KB |
| Sagopa Kajmer — Bir Pesimistin Gözyaşları | 60 KB | 8 KB |

Yani yedek yol birkaç yüz değil birkaç kilobayta mal oluyor, şarkı değişiminde
butonlar gözle görülür şekilde donmuyor.

### Kapak neden renkli değil

Gördüğün akıcı renkli kapaklı projeler **renkli TFT** kullanıyor — genelde
ST7789 240×240 SPI panel. 0.96" SSD1306 ise 128×64 ve **1 bit**: ara ton yok,
yedi kat az piksel. Yukarıdaki her şey bu panelin dürüstçe yapabileceği şey,
renkli bir tasarımın kırpılmış hâli değil.

---

## Nasıl çalışıyor?

```
   butonlar ──► loop() ──► spotifyRequest()  ──HTTPS──►  api.spotify.com
                   │                                          │
                   │           ┌── refreshAccessToken() ──►  accounts.spotify.com
                   │           │     (sadece token'ın bitmesine ~60 sn kala)
                   ▼           │
               PlayerState ◄── pollPlayer()  GET /v1/me/player
                   │
                   │  sarki kimligi degisti mi?
                   ├──────────────► fetchCover()  ──► i.scdn.co   (64x64 JPEG)
                   │                                   └► dither ─┐
                   ├──────────────► fetchLyrics() ──► lrclib.net  │
                   │                                   └► LRC ────┤
                   ▼                                              ▼
               render() ──I²C──► SSD1306        coverBits[] / lyrics[]
```

* **Her turda en fazla bir indirme.** Kapak ve sözler ayrı ayrı bloklayan HTTP
  çağrıları. Şarkı değişince ikisi de kuyruğa giriyor ama tur başına yalnızca
  biri işleniyor, böylece butonlar arka arkaya iki gidiş-dönüş boyunca
  donmuyor. Önce kapak alınıyor — ilk on saniye ekranda o var.
* **`loop()` içinde `delay()` yok.** Butonlar her turda okunuyor, bu yüzden
  tepki anında; tek bloklayan şey HTTP çağrısının kendisi.
* **Uyarlanabilir sorgu aralığı** — çalarken 4 sn, boştayken 12 sn, buton
  basımından hemen sonra 700 ms. Spotify'ın limitlerinin çok altında.
* **Yerel ilerleme tahmini** — ilerleme çubuğu sorgular arasında `millis()` ile
  ilerliyor, yani 4 saniyede bir zıplamak yerine akıcı hareket ediyor.
* **Filtreli JSON ayrıştırma** — ArduinoJson `Filter` ile sadece ekranda çizilen
  yedi alan alınıyor; ~10 KB'lık cevabın tamamı hiç RAM'de ağaç olarak
  tutulmuyor.
* **Kayan yazı (marquee)** — 128 px'den geniş başlıklar için.
* **UTF-8 → ASCII dönüşümü** — `Şarkı`, `Öyle`, `Güneş` gibi Türkçe karakterler
  küçük bitmap fontta boş kutu olarak çıkmasın diye. Latin-Extended bir U8g2
  fontuna geçersen `config.h` içinde `FOLD_UNICODE_TO_ASCII 0` yap.
* **Ekran yalan söylemez.** Her hata durumunun kendi mesajı var — Wi-Fi yok,
  token reddedildi, aktif cihaz yok, HTTP hatası (kodu ile birlikte).

---

## Sorun giderme

| Belirti | Sebep / çözüm |
|---------|---------------|
| OLED tamamen boş | I²C adresi yanlış. `tools/I2CScanner/I2CScanner.ino` yükle, yazdırdığı adresi `OLED_I2C_ADDR`'a gir. Ayrıca VCC'nin **3V3**'te olduğundan emin ol, 5 V değil. |
| `INVALID_CLIENT: Invalid redirect URI` | `localhost` kaydetmişsin. Harfi harfine `http://127.0.0.1:8888/callback` olmalı. |
| `Token HATASI` / HTTP 400 | Client ID/secret uyuşmuyor ya da refresh token iptal edilmiş. `get_refresh_token.py`'yi tekrar çalıştır. |
| `aktif cihaz yok` (HTTP 204) | Hesabında hiçbir yerde müzik çalmıyor. Spotify'ı aç, bir kere play'e bas. |
| Play/pause **403** dönüyor | Ücretsiz hesap ya da cihaz o işlemi kısıtlıyor. Komut kontrolü **Premium** ister. |
| Kart durup dururken yeniden başlıyor | GPIO 35/36/37 kullanmışsın. **N16R8**'de bunlar octal PSRAM'e bağlı. |
| Buton hiçbir şey yapmıyor | 4 bacaklı tact butonlar ikişerli bağlıdır — butonu 90° çevir. |
| `baglanti kurulamadi` + negatif kod | Wi-Fi ayakta ama çağrı tamamlanmadı: bağlantı reddedildi, TLS el sıkışması başarısız oldu ya da okuma zaman aşımına uğradı. Genelde geçici; firmware soketi düşürüp bir sonraki sorguda tekrar deniyor. |
| Sözü olduğunu bildiğin şarkıda söz gelmiyor | lrclib **Spotify'ın bildirdiği ilk sanatçıya** göre eşleştiriyor. Remix'ler ve orijinalinden farklı künyeye sahip feat'ler sık ıskalanıyor. |
| `JsonDocument` / `DeserializationOption::Filter` derleme hatası | ArduinoJson v6 kuruluymuş. Bu sketch **v7.x** istiyor — Library Manager'dan güncelle. |

---

## Güvenlik notları

* `config.h` senin Wi-Fi şifreni, Spotify client secret'ını ve refresh token'ını
  **flash'ta düz metin olarak** tutar. Gitignore'da ama karta fiziksel erişimi
  olan biri `esptool.py read_flash` ile bunları çıkarabilir. Kartı sır taşıyan
  bir cihaz gibi düşün; kaybedersen
  <https://www.spotify.com/account/apps/> adresinden erişimi iptal et.
* TLS `setInsecure()` kullanıyor — sertifika zinciri doğrulanmıyor. Spotify'ın
  kök sertifikasını sabitlemek, onlar sertifikayı yenilediği gün cihazı
  çalışmaz hale getirir; kablodan geçen tek şey de zaten yalnızca oynatma
  kontrolüyle sınırlı bir token. Doğrulama istersen `tls.setCACert(...)` ekle,
  ama sertifika yenilendiğinde tekrar yüklemen gerekeceğini bil.
* Bu repoyu klonlayan herkes **kendi** Spotify uygulamasını açar ve kendi
  sahibidir; benim Premium durumum senin kurulumunu etkilemez.

---

---

## Proje

| | |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | Kapsam, geliştirme kurulumu, kod stili, PR süreci |
| [SECURITY.md](SECURITY.md) | Tehdit modeli, 90 günlük koordineli ifşa, kabul edilen ödünler |
| [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) | Contributor Covenant v2.1 |
| [CHANGELOG.md](CHANGELOG.md) | Keep a Changelog / SemVer |
| [docs/wiring.md](docs/wiring.md) | Pin şeması, diyagram, ESP32-S3 N16R8 pin tuzakları |
| [docs/github-hardening-checklist.md](docs/github-hardening-checklist.md) | Yayınladıktan sonra açılacak depo ayarları |

### Sürekli entegrasyon (CI)

CI her push'ta üç sketch'i de gerçek ESP32-S3 toolchain'iyle derliyor, tüm geçmiş
üzerinde gitleaks taraması yapıyor ve `config.h` takip edilirse hata veriyor.

### İlk commit'ten önce

```bash
sh tools/install-hooks.sh
```

Staged bir `config.h`'yi ya da gerçeğe benzeyen bir kimlik bilgisini engelleyen
pre-commit kancasını kurar. `config.h` zaten gitignore'da — kanca ikinci katman,
GitHub'ın Push Protection'ı ise üçüncü.

## Teşekkür

[koenll23/ESP32-Spotify-Controller](https://github.com/koenll23/ESP32-Spotify-Controller)
projesinden ilham alındı (klasik ESP32 + ST7735 SPI TFT). Bu sürüm ESP32-S3,
I²C SSD1306, bloklamayan ana döngü ve Şubat 2026 Spotify API kuralları için
sıfırdan yazıldı.

MIT lisanslı — [LICENSE](LICENSE).
