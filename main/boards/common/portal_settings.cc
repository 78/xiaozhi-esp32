#include "portal_settings.h"

#include "mcp_tools.h"
#include "ota.h"
#include "settings.h"

#include <nvs.h>

namespace {
using namespace wifi_config;

constexpr Translation kOtaTranslations[] = {
    {"ar-SA", "ota_url.label", "عنوان OTA مخصص"},
    {"ar-SA", "ota_url.invalid", "أدخل عنوان HTTP(S) بطول 255 بايت كحد أقصى، أو اترك الحقل فارغًا."},
    {"bg-BG", "ota_url.label", "Персонализиран OTA URL"},
    {"bg-BG", "ota_url.invalid", "Въведете HTTP(S) адрес до 255 байта или оставете празно."},
    {"ca-ES", "ota_url.label", "URL OTA personalitzat"},
    {"ca-ES", "ota_url.invalid",
     "Introdueix un URL HTTP(S) de fins a 255 bytes o deixa el camp buit."},
    {"cs-CZ", "ota_url.label", "Vlastní OTA URL"},
    {"cs-CZ", "ota_url.invalid",
     "Zadejte HTTP(S) adresu do 255 bajtů, nebo ponechte pole prázdné."},
    {"da-DK", "ota_url.label", "Brugerdefineret OTA URL"},
    {"da-DK", "ota_url.invalid",
     "Indtast en HTTP(S)-adresse på højst 255 byte, eller lad feltet stå tomt."},
    {"de-DE", "ota_url.label", "Benutzerdefinierte OTA-URL"},
    {"de-DE", "ota_url.invalid",
     "Eine HTTP(S)-URL mit maximal 255 Byte eingeben oder das Feld leer lassen."},
    {"el-GR", "ota_url.label", "Προσαρμοσμένη διεύθυνση OTA"},
    {"el-GR", "ota_url.invalid", "Εισαγάγετε URL HTTP(S) έως 255 byte ή αφήστε το πεδίο κενό."},
    {"es-ES", "ota_url.label", "URL OTA personalizada"},
    {"es-ES", "ota_url.invalid",
     "Introduce una URL HTTP(S) de hasta 255 bytes o deja el campo vacío."},
    {"fa-IR", "ota_url.label", "آدرس OTA سفارشی"},
    {"fa-IR", "ota_url.invalid",
     "یک نشانی HTTP(S) با حداکثر 255 بایت وارد کنید یا فیلد را خالی بگذارید."},
    {"fi-FI", "ota_url.label", "Mukautettu OTA-osoite"},
    {"fi-FI", "ota_url.invalid",
     "Anna enintään 255 tavun HTTP(S)-osoite tai jätä kenttä tyhjäksi."},
    {"fil-PH", "ota_url.label", "Custom OTA URL"},
    {"fil-PH", "ota_url.invalid",
     "Maglagay ng HTTP(S) URL na hanggang 255 byte o iwanang blangko."},
    {"fr-FR", "ota_url.label", "URL OTA personnalisée"},
    {"fr-FR", "ota_url.invalid",
     "Saisissez une URL HTTP(S) de 255 octets maximum ou laissez le champ vide."},
    {"he-IL", "ota_url.label", "כתובת OTA מותאמת אישית"},
    {"he-IL", "ota_url.invalid",
     "יש להזין כתובת HTTP(S) באורך של עד 255 בתים, או להשאיר את השדה ריק."},
    {"hi-IN", "ota_url.label", "कस्टम OTA URL"},
    {"hi-IN", "ota_url.invalid", "अधिकतम 255 बाइट का HTTP(S) पता दर्ज करें या फ़ील्ड खाली छोड़ दें।"},
    {"hr-HR", "ota_url.label", "Prilagođeni OTA URL"},
    {"hr-HR", "ota_url.invalid",
     "Unesite HTTP(S) adresu do 255 bajtova ili ostavite polje prazno."},
    {"hu-HU", "ota_url.label", "Egyéni OTA URL"},
    {"hu-HU", "ota_url.invalid",
     "Adjon meg egy legfeljebb 255 bájtos HTTP(S)-címet, vagy hagyja üresen a mezőt."},
    {"id-ID", "ota_url.label", "URL OTA Kustom"},
    {"id-ID", "ota_url.invalid", "Masukkan URL HTTP(S) maksimal 255 byte atau biarkan kosong."},
    {"it-IT", "ota_url.label", "URL OTA personalizzato"},
    {"it-IT", "ota_url.invalid",
     "Inserisci un URL HTTP(S) di massimo 255 byte o lascia il campo vuoto."},
    {"ja-JP", "ota_url.label", "カスタムOTA URL"},
    {"ja-JP", "ota_url.invalid", "255 バイト以内の HTTP(S) URL を入力するか、空欄にしてください。"},
    {"ko-KR", "ota_url.label", "사용자 정의 OTA URL"},
    {"ko-KR", "ota_url.invalid", "최대 255바이트의 HTTP(S) URL을 입력하거나 비워 두세요."},
    {"ms-MY", "ota_url.label", "URL OTA Tersuai"},
    {"ms-MY", "ota_url.invalid", "Masukkan URL HTTP(S) sehingga 255 bait atau biarkan kosong."},
    {"nb-NO", "ota_url.label", "Egendefinert OTA-URL"},
    {"nb-NO", "ota_url.invalid",
     "Skriv inn en HTTP(S)-adresse på maks. 255 byte, eller la feltet stå tomt."},
    {"nl-NL", "ota_url.label", "Aangepaste OTA-URL"},
    {"nl-NL", "ota_url.invalid",
     "Voer een HTTP(S)-URL van maximaal 255 bytes in of laat het veld leeg."},
    {"pl-PL", "ota_url.label", "Niestandardowy adres URL OTA"},
    {"pl-PL", "ota_url.invalid",
     "Wpisz adres HTTP(S) o długości do 255 bajtów lub pozostaw pole puste."},
    {"pt-PT", "ota_url.label", "URL OTA personalizado"},
    {"pt-PT", "ota_url.invalid", "Introduza um URL HTTP(S) até 255 bytes ou deixe o campo vazio."},
    {"ro-RO", "ota_url.label", "URL OTA personalizat"},
    {"ro-RO", "ota_url.invalid",
     "Introduceți un URL HTTP(S) de cel mult 255 de octeți sau lăsați câmpul gol."},
    {"ru-RU", "ota_url.label", "Пользовательский URL OTA"},
    {"ru-RU", "ota_url.invalid",
     "Введите HTTP(S) URL длиной до 255 байт или оставьте поле пустым."},
    {"sk-SK", "ota_url.label", "Vlastná URL OTA"},
    {"sk-SK", "ota_url.invalid",
     "Zadajte HTTP(S) adresu s najviac 255 bajtmi alebo nechajte pole prázdne."},
    {"sl-SI", "ota_url.label", "Prilagojen URL OTA"},
    {"sl-SI", "ota_url.invalid",
     "Vnesite naslov HTTP(S) z največ 255 bajti ali pustite polje prazno."},
    {"sr-RS", "ota_url.label", "Прилагођени OTA URL"},
    {"sr-RS", "ota_url.invalid", "Унесите HTTP(S) адресу до 255 бајтова или оставите поље празно."},
    {"sv-SE", "ota_url.label", "Anpassad OTA-URL"},
    {"sv-SE", "ota_url.invalid",
     "Ange en HTTP(S)-adress på högst 255 byte eller lämna fältet tomt."},
    {"th-TH", "ota_url.label", "URL OTA กำหนดเอง"},
    {"th-TH", "ota_url.invalid", "ป้อน URL HTTP(S) ไม่เกิน 255 ไบต์ หรือเว้นว่างไว้"},
    {"tr-TR", "ota_url.label", "Özel OTA URL"},
    {"tr-TR", "ota_url.invalid",
     "En fazla 255 baytlık bir HTTP(S) adresi girin veya alanı boş bırakın."},
    {"uk-UA", "ota_url.label", "Користувацька URL-адреса OTA"},
    {"uk-UA", "ota_url.invalid",
     "Введіть HTTP(S) URL завдовжки до 255 байтів або залиште поле порожнім."},
    {"vi-VN", "ota_url.label", "Địa chỉ OTA tùy chỉnh"},
    {"vi-VN", "ota_url.invalid", "Nhập URL HTTP(S) tối đa 255 byte hoặc để trống."},
    {"zh-CN", "ota_url.help", "留空使用默认 OTA 服务器。"},
    {"zh-CN", "ota_url.label", "自定义 OTA 地址"},
    {"zh-CN", "ota_url.invalid", "请输入 HTTP(S) 地址（最多 255 字节），或留空。"},
    {"zh-TW", "ota_url.label", "自定義 OTA 位址"},
    {"zh-TW", "ota_url.invalid", "請輸入 HTTP(S) 位址（最多 255 位元組），或留空。"},
};
constexpr Translation kSleepTranslations[] = {
    {"ar-SA", "title", "وضع السكون"},
    {"ar-SA", "enabled.label", "وضع السكون"},
    {"ar-SA", "dim.label", "تعتيم الشاشة بعد"},
    {"ar-SA", "off.label", "إيقاف التشغيل بعد"},
    {"ar-SA", "dim.unit", "دقيقة"},
    {"ar-SA", "off.unit", "دقيقة"},
    {"ar-SA", "off.order", "يجب أن يكون وقت إيقاف التشغيل بعد تعتيم الشاشة."},
    {"ar-SA", "clock.label", "إظهار الساعة بعد"},
    {"ar-SA", "clock.unit", "دقيقة"},
    {"ar-SA", "clock.order", "يجب أن تبدأ الساعة بعد التعتيم وقبل إيقاف التشغيل."},
    {"ar-SA", "clock_24h.label", "ساعة بنظام 24 ساعة"},
    {"bg-BG", "title", "Режим на заспиване"},
    {"bg-BG", "enabled.label", "Режим на заспиване"},
    {"bg-BG", "dim.label", "Затъмняване след"},
    {"bg-BG", "off.label", "Изключване след"},
    {"bg-BG", "dim.unit", "мин"},
    {"bg-BG", "off.unit", "мин"},
    {"bg-BG", "off.order", "Времето за изключване трябва да е след времето за затъмняване."},
    {"bg-BG", "clock.label", "Показване на часовник след"},
    {"bg-BG", "clock.unit", "мин"},
    {"bg-BG", "clock.order", "Часовникът трябва да започне след затъмняването и преди изключването."},
    {"bg-BG", "clock_24h.label", "24-часов часовник"},
    {"ca-ES", "title", "Mode de repòs"},
    {"ca-ES", "enabled.label", "Mode de repòs"},
    {"ca-ES", "dim.label", "Atenua la pantalla al cap de"},
    {"ca-ES", "off.label", "Apaga el dispositiu al cap de"},
    {"ca-ES", "dim.unit", "min"},
    {"ca-ES", "off.unit", "min"},
    {"ca-ES", "off.order", "L'apagada ha de ser posterior a l'atenuació de la pantalla."},
    {"ca-ES", "clock.label", "Mostra el rellotge al cap de"},
    {"ca-ES", "clock.unit", "min"},
    {"ca-ES", "clock.order", "El rellotge ha de començar després de l'atenuació i abans de l'apagada."},
    {"ca-ES", "clock_24h.label", "Rellotge de 24 hores"},
    {"cs-CZ", "title", "Režim spánku"},
    {"cs-CZ", "enabled.label", "Režim spánku"},
    {"cs-CZ", "dim.label", "Ztlumit displej po"},
    {"cs-CZ", "off.label", "Vypnout zařízení po"},
    {"cs-CZ", "dim.unit", "min"},
    {"cs-CZ", "off.unit", "min"},
    {"cs-CZ", "off.order", "Vypnutí musí nastat později než ztlumení displeje."},
    {"cs-CZ", "clock.label", "Zobrazit hodiny po"},
    {"cs-CZ", "clock.unit", "min"},
    {"cs-CZ", "clock.order", "Hodiny se musí spustit po ztlumení a před vypnutím."},
    {"cs-CZ", "clock_24h.label", "24hodinové hodiny"},
    {"da-DK", "title", "Dvaletilstand"},
    {"da-DK", "enabled.label", "Dvaletilstand"},
    {"da-DK", "dim.label", "Dæmp skærmen efter"},
    {"da-DK", "off.label", "Sluk enheden efter"},
    {"da-DK", "dim.unit", "min"},
    {"da-DK", "off.unit", "min"},
    {"da-DK", "off.order", "Enheden skal slukke senere, end skærmen dæmpes."},
    {"da-DK", "clock.label", "Vis ur efter"},
    {"da-DK", "clock.unit", "min"},
    {"da-DK", "clock.order", "Uret skal starte efter nedtoning og før slukning."},
    {"da-DK", "clock_24h.label", "24-timers ur"},
    {"de-DE", "title", "Ruhemodus"},
    {"de-DE", "enabled.label", "Ruhemodus"},
    {"de-DE", "dim.label", "Display dimmen nach"},
    {"de-DE", "off.label", "Gerät ausschalten nach"},
    {"de-DE", "dim.unit", "Min."},
    {"de-DE", "off.unit", "Min."},
    {"de-DE", "off.order", "Das Ausschalten muss später als das Dimmen erfolgen."},
    {"de-DE", "clock.label", "Uhr anzeigen nach"},
    {"de-DE", "clock.unit", "Min."},
    {"de-DE", "clock.order", "Die Uhr muss nach dem Abdunkeln und vor dem Ausschalten starten."},
    {"de-DE", "clock_24h.label", "24-Stunden-Uhr"},
    {"el-GR", "title", "Λειτουργία ύπνου"},
    {"el-GR", "enabled.label", "Λειτουργία ύπνου"},
    {"el-GR", "dim.label", "Μείωση φωτεινότητας μετά από"},
    {"el-GR", "off.label", "Απενεργοποίηση μετά από"},
    {"el-GR", "dim.unit", "λεπτά"},
    {"el-GR", "off.unit", "λεπτά"},
    {"el-GR", "off.order", "Η απενεργοποίηση πρέπει να γίνεται μετά τη μείωση φωτεινότητας."},
    {"el-GR", "clock.label", "Εμφάνιση ρολογιού μετά από"},
    {"el-GR", "clock.unit", "λεπτά"},
    {"el-GR", "clock.order", "Το ρολόι πρέπει να ξεκινά μετά το θαμπωμά και πριν το τερματισμό."},
    {"el-GR", "clock_24h.label", "Ρολόι 24 ωρών"},
    {"es-ES", "title", "Modo de suspensión"},
    {"es-ES", "enabled.label", "Modo de suspensión"},
    {"es-ES", "dim.label", "Atenuar pantalla tras"},
    {"es-ES", "off.label", "Apagar dispositivo tras"},
    {"es-ES", "dim.unit", "min"},
    {"es-ES", "off.unit", "min"},
    {"es-ES", "off.order", "El apagado debe ser posterior a la atenuación de la pantalla."},
    {"es-ES", "clock.label", "Mostrar reloj después de"},
    {"es-ES", "clock.unit", "min"},
    {"es-ES", "clock.order", "El reloj debe empezar tras la atenuación y antes del apagado."},
    {"es-ES", "clock_24h.label", "Reloj de 24 horas"},
    {"fa-IR", "title", "حالت خواب"},
    {"fa-IR", "enabled.label", "حالت خواب"},
    {"fa-IR", "dim.label", "کم‌نور شدن صفحه پس از"},
    {"fa-IR", "off.label", "خاموش شدن دستگاه پس از"},
    {"fa-IR", "dim.unit", "دقیقه"},
    {"fa-IR", "off.unit", "دقیقه"},
    {"fa-IR", "off.order",
     "زمان خاموش شدن باید بیشتر از زمان کم‌نور شدن صفحه "
     "باشد."},
    {"fa-IR", "clock.label", "نمایش ساعت پس از"},
    {"fa-IR", "clock.unit", "دقیقه"},
    {"fa-IR", "clock.order", "ساعت باید پس از کم‌نور شدن و قبل از خاموش شدن شروع شود."},
    {"fa-IR", "clock_24h.label", "ساعت ۲۴ ساعته"},
    {"fi-FI", "title", "Lepotila"},
    {"fi-FI", "enabled.label", "Lepotila"},
    {"fi-FI", "dim.label", "Himmennä näyttö viiveellä"},
    {"fi-FI", "off.label", "Sammuta laite viiveellä"},
    {"fi-FI", "dim.unit", "min"},
    {"fi-FI", "off.unit", "min"},
    {"fi-FI", "off.order", "Sammutusviiveen on oltava näytön himmennysviivettä pidempi."},
    {"fi-FI", "clock.label", "Näytä kello, kun aikaa on kulunut"},
    {"fi-FI", "clock.unit", "min"},
    {"fi-FI", "clock.order", "Kellon on aloitettava himmennyksen jälkeen ja ennen sammutusta."},
    {"fi-FI", "clock_24h.label", "24-tuntinen kello"},
    {"fil-PH", "title", "Mode ng pagtulog"},
    {"fil-PH", "enabled.label", "Mode ng pagtulog"},
    {"fil-PH", "dim.label", "Padilimin ang screen pagkalipas ng"},
    {"fil-PH", "off.label", "Patayin ang device pagkalipas ng"},
    {"fil-PH", "dim.unit", "min"},
    {"fil-PH", "off.unit", "min"},
    {"fil-PH", "off.order", "Dapat mas huli ang pagpatay kaysa sa pagdilim ng screen."},
    {"fr-FR", "title", "Mode veille"},
    {"fr-FR", "enabled.label", "Mode veille"},
    {"fr-FR", "dim.label", "Atténuer l'écran après"},
    {"fr-FR", "off.label", "Éteindre l'appareil après"},
    {"fr-FR", "dim.unit", "min"},
    {"fr-FR", "off.unit", "min"},
    {"fr-FR", "off.order", "L'extinction doit avoir lieu après l'atténuation de l'écran."},
    {"fr-FR", "clock.label", "Afficher l'horloge après"},
    {"fr-FR", "clock.unit", "min"},
    {"fr-FR", "clock.order", "L'horloge doit démarrer après la mise en veille et avant l'extinction."},
    {"fr-FR", "clock_24h.label", "Horloge 24 h"},
    {"he-IL", "title", "מצב שינה"},
    {"he-IL", "enabled.label", "מצב שינה"},
    {"he-IL", "dim.label", "עמעום המסך לאחר"},
    {"he-IL", "off.label", "כיבוי המכשיר לאחר"},
    {"he-IL", "dim.unit", "דק׳"},
    {"he-IL", "off.unit", "דק׳"},
    {"he-IL", "off.order", "הכיבוי חייב להתרחש לאחר עמעום המסך."},
    {"he-IL", "clock.label", "הצג שעון לאחר"},
    {"he-IL", "clock.unit", "דק׳"},
    {"he-IL", "clock.order", "השעון חייב להתחיל לאחר העמעום ולפני הכיבוי."},
    {"he-IL", "clock_24h.label", "שעון 24 שעות"},
    {"hi-IN", "title", "स्लीप मोड"},
    {"hi-IN", "enabled.label", "स्लीप मोड"},
    {"hi-IN", "dim.label", "स्क्रीन मंद होने का समय"},
    {"hi-IN", "off.label", "डिवाइस बंद होने का समय"},
    {"hi-IN", "dim.unit", "मिनट"},
    {"hi-IN", "off.unit", "मिनट"},
    {"hi-IN", "off.order", "बंद होने का समय स्क्रीन मंद होने के समय से अधिक होना चाहिए।"},
    {"hi-IN", "clock.label", "घड़ी दिखाएँ, इसके बाद"},
    {"hi-IN", "clock.unit", "मिनट"},
    {"hi-IN", "clock.order", "घड़ी डिमिंग के बाद और पावर ऑफ से पहले शुरू होनी चाहिए।"},
    {"hi-IN", "clock_24h.label", "24-घंटे की घड़ी"},
    {"hr-HR", "title", "Način mirovanja"},
    {"hr-HR", "enabled.label", "Način mirovanja"},
    {"hr-HR", "dim.label", "Zatamni zaslon nakon"},
    {"hr-HR", "off.label", "Isključi uređaj nakon"},
    {"hr-HR", "dim.unit", "min"},
    {"hr-HR", "off.unit", "min"},
    {"hr-HR", "off.order", "Isključivanje mora biti nakon zatamnjenja zaslona."},
    {"hr-HR", "clock.label", "Prikaži sat nakon"},
    {"hr-HR", "clock.unit", "min"},
    {"hr-HR", "clock.order", "Sat se mora uključiti nakon zatamnjenja i prije isključivanja."},
    {"hr-HR", "clock_24h.label", "24-satni sat"},
    {"hu-HU", "title", "Alvó mód"},
    {"hu-HU", "enabled.label", "Alvó mód"},
    {"hu-HU", "dim.label", "Kijelző halványítása ennyi idő után"},
    {"hu-HU", "off.label", "Kikapcsolás ennyi idő után"},
    {"hu-HU", "dim.unit", "perc"},
    {"hu-HU", "off.unit", "perc"},
    {"hu-HU", "off.order", "A kikapcsolásnak a kijelző halványítása után kell történnie."},
    {"hu-HU", "clock.label", "Óra megjelenítése ennyi után"},
    {"hu-HU", "clock.unit", "perc"},
    {"hu-HU", "clock.order", "Az órának a sötétítés után és a kikapcsolás előtt kell elindulnia."},
    {"hu-HU", "clock_24h.label", "24 órás óra"},
    {"id-ID", "title", "Mode tidur"},
    {"id-ID", "enabled.label", "Mode tidur"},
    {"id-ID", "dim.label", "Redupkan layar setelah"},
    {"id-ID", "off.label", "Matikan perangkat setelah"},
    {"id-ID", "dim.unit", "menit"},
    {"id-ID", "off.unit", "menit"},
    {"id-ID", "off.order", "Waktu mati harus lebih lama daripada waktu peredupan layar."},
    {"id-ID", "clock.label", "Tampilkan jam setelah"},
    {"id-ID", "clock.unit", "menit"},
    {"id-ID", "clock.order", "Jam harus mulai setelah redup dan sebelum mati."},
    {"id-ID", "clock_24h.label", "Jam 24 jam"},
    {"it-IT", "title", "Modalità sospensione"},
    {"it-IT", "enabled.label", "Modalità sospensione"},
    {"it-IT", "dim.label", "Attenua schermo dopo"},
    {"it-IT", "off.label", "Spegni dispositivo dopo"},
    {"it-IT", "dim.unit", "min"},
    {"it-IT", "off.unit", "min"},
    {"it-IT", "off.order", "Lo spegnimento deve avvenire dopo l'attenuazione dello schermo."},
    {"it-IT", "clock.label", "Mostra orologio dopo"},
    {"it-IT", "clock.unit", "min"},
    {"it-IT", "clock.order", "L'orologio deve iniziare dopo l'oscuramento e prima dello spegnimento."},
    {"it-IT", "clock_24h.label", "Orologio a 24 ore"},
    {"ja-JP", "title", "スリープモード"},
    {"ja-JP", "enabled.label", "スリープモード"},
    {"ja-JP", "dim.label", "画面減光まで"},
    {"ja-JP", "off.label", "電源オフまで"},
    {"ja-JP", "dim.unit", "分"},
    {"ja-JP", "off.unit", "分"},
    {"ja-JP", "off.order", "電源オフの時間は画面減光の時間より長くしてください。"},
    {"ja-JP", "clock.label", "時計を表示するまで"},
    {"ja-JP", "clock.unit", "分"},
    {"ja-JP", "clock.order", "時計は画面オフ後、電源オフ前に開始する必要があります。"},
    {"ja-JP", "clock_24h.label", "24時間表示"},
    {"ko-KR", "title", "절전 모드"},
    {"ko-KR", "enabled.label", "절전 모드"},
    {"ko-KR", "dim.label", "화면 어두워짐까지"},
    {"ko-KR", "off.label", "전원 꺼짐까지"},
    {"ko-KR", "dim.unit", "분"},
    {"ko-KR", "off.unit", "분"},
    {"ko-KR", "off.order", "전원이 꺼지는 시간은 화면이 어두워지는 시간보다 길어야 합니다."},
    {"ko-KR", "clock.label", "시계 표시 시간 후"},
    {"ko-KR", "clock.unit", "분"},
    {"ko-KR", "clock.order", "시계는 화면이 어두워진 후, 전원이 꺼지기 전에 시작해야 합니다."},
    {"ko-KR", "clock_24h.label", "24시간제"},
    {"ms-MY", "title", "Mod tidur"},
    {"ms-MY", "enabled.label", "Mod tidur"},
    {"ms-MY", "dim.label", "Malapkan skrin selepas"},
    {"ms-MY", "off.label", "Matikan peranti selepas"},
    {"ms-MY", "dim.unit", "minit"},
    {"ms-MY", "off.unit", "minit"},
    {"ms-MY", "off.order",
     "Masa peranti dimatikan mesti lebih lama daripada masa skrin dimalapkan."},
    {"ms-MY", "clock.label", "Paparkan jam selepas"},
    {"ms-MY", "clock.unit", "minit"},
    {"ms-MY", "clock.order", "Jam mesti bermula selepas malap dan sebelum dimatikan."},
    {"ms-MY", "clock_24h.label", "Jam 24 jam"},
    {"nb-NO", "title", "Hvilemodus"},
    {"nb-NO", "enabled.label", "Hvilemodus"},
    {"nb-NO", "dim.label", "Demp skjermen etter"},
    {"nb-NO", "off.label", "Slå av enheten etter"},
    {"nb-NO", "dim.unit", "min"},
    {"nb-NO", "off.unit", "min"},
    {"nb-NO", "off.order", "Enheten må slås av senere enn skjermen dempes."},
    {"nb-NO", "clock.label", "Vis klokke etter"},
    {"nb-NO", "clock.unit", "min"},
    {"nb-NO", "clock.order", "Klokken må starte etter neddimming og før avstenging."},
    {"nb-NO", "clock_24h.label", "24-timers klokke"},
    {"nl-NL", "title", "Slaapstand"},
    {"nl-NL", "enabled.label", "Slaapstand"},
    {"nl-NL", "dim.label", "Scherm dimmen na"},
    {"nl-NL", "off.label", "Apparaat uitschakelen na"},
    {"nl-NL", "dim.unit", "min"},
    {"nl-NL", "off.unit", "min"},
    {"nl-NL", "off.order", "Uitschakelen moet later plaatsvinden dan het dimmen van het scherm."},
    {"nl-NL", "clock.label", "Toon klok na"},
    {"nl-NL", "clock.unit", "min"},
    {"nl-NL", "clock.order", "De klok moet starten na dimmen en voor uitschakelen."},
    {"nl-NL", "clock_24h.label", "24-uurs klok"},
    {"pl-PL", "title", "Tryb uśpienia"},
    {"pl-PL", "enabled.label", "Tryb uśpienia"},
    {"pl-PL", "dim.label", "Przyciemnij ekran po"},
    {"pl-PL", "off.label", "Wyłącz urządzenie po"},
    {"pl-PL", "dim.unit", "min"},
    {"pl-PL", "off.unit", "min"},
    {"pl-PL", "off.order", "Wyłączenie musi nastąpić później niż przyciemnienie ekranu."},
    {"pl-PL", "clock.label", "Pokaż zegar po"},
    {"pl-PL", "clock.unit", "min"},
    {"pl-PL", "clock.order", "Zegar musi włączyć się po ściemnieniu i przed wyłączeniem."},
    {"pl-PL", "clock_24h.label", "Zegar 24-godzinny"},
    {"pt-PT", "title", "Modo de suspensão"},
    {"pt-PT", "enabled.label", "Modo de suspensão"},
    {"pt-PT", "dim.label", "Reduzir brilho após"},
    {"pt-PT", "off.label", "Desligar dispositivo após"},
    {"pt-PT", "dim.unit", "min"},
    {"pt-PT", "off.unit", "min"},
    {"pt-PT", "off.order", "O dispositivo deve desligar-se depois de o brilho ser reduzido."},
    {"pt-PT", "clock.label", "Mostrar relógio após"},
    {"pt-PT", "clock.unit", "min"},
    {"pt-PT", "clock.order", "O relógio deve começar após o escurecimento e antes do desligamento."},
    {"pt-PT", "clock_24h.label", "Relógio de 24 horas"},
    {"ro-RO", "title", "Mod repaus"},
    {"ro-RO", "enabled.label", "Mod repaus"},
    {"ro-RO", "dim.label", "Reduce luminozitatea după"},
    {"ro-RO", "off.label", "Oprește dispozitivul după"},
    {"ro-RO", "dim.unit", "min"},
    {"ro-RO", "off.unit", "min"},
    {"ro-RO", "off.order", "Oprirea trebuie să aibă loc după reducerea luminozității."},
    {"ro-RO", "clock.label", "Afișează ceasul după"},
    {"ro-RO", "clock.unit", "min"},
    {"ro-RO", "clock.order", "Ceasul trebuie să pornească după diminuarea ecranului și înainte de oprire."},
    {"ro-RO", "clock_24h.label", "Ceas de 24 de ore"},
    {"ru-RU", "title", "Режим сна"},
    {"ru-RU", "enabled.label", "Режим сна"},
    {"ru-RU", "dim.label", "Затемнение через"},
    {"ru-RU", "off.label", "Выключение через"},
    {"ru-RU", "dim.unit", "мин"},
    {"ru-RU", "off.unit", "мин"},
    {"ru-RU", "off.order", "Время выключения должно быть больше времени затемнения."},
    {"ru-RU", "clock.label", "Показывать часы через"},
    {"ru-RU", "clock.unit", "мин"},
    {"ru-RU", "clock.order", "Часы должны включаться после затемнения и до выключения."},
    {"ru-RU", "clock_24h.label", "24-часовой формат"},
    {"sk-SK", "title", "Režim spánku"},
    {"sk-SK", "enabled.label", "Režim spánku"},
    {"sk-SK", "dim.label", "Stlmiť displej po"},
    {"sk-SK", "off.label", "Vypnúť zariadenie po"},
    {"sk-SK", "dim.unit", "min"},
    {"sk-SK", "off.unit", "min"},
    {"sk-SK", "off.order", "Vypnutie musí nastať neskôr než stlmenie displeja."},
    {"sk-SK", "clock.label", "Zobraziť hodiny po"},
    {"sk-SK", "clock.unit", "min"},
    {"sk-SK", "clock.order", "Hodiny sa musia spustiť po stlmení a pred vypnutím."},
    {"sk-SK", "clock_24h.label", "24-hodinové hodiny"},
    {"sl-SI", "title", "Način spanja"},
    {"sl-SI", "enabled.label", "Način spanja"},
    {"sl-SI", "dim.label", "Zatemni zaslon po"},
    {"sl-SI", "off.label", "Izklopi napravo po"},
    {"sl-SI", "dim.unit", "min"},
    {"sl-SI", "off.unit", "min"},
    {"sl-SI", "off.order", "Izklop mora biti poznejši od zatemnitve zaslona."},
    {"sl-SI", "clock.label", "Prikaži uro čez"},
    {"sl-SI", "clock.unit", "min"},
    {"sl-SI", "clock.order", "Ura se mora vklopiti po zatemnitvi in pred izklopom."},
    {"sl-SI", "clock_24h.label", "24-urna ura"},
    {"sr-RS", "title", "Режим спавања"},
    {"sr-RS", "enabled.label", "Режим спавања"},
    {"sr-RS", "dim.label", "Затамни екран након"},
    {"sr-RS", "off.label", "Искључи уређај након"},
    {"sr-RS", "dim.unit", "мин"},
    {"sr-RS", "off.unit", "мин"},
    {"sr-RS", "off.order", "Искључивање мора бити касније од затамњења екрана."},
    {"sr-RS", "clock.label", "Прикажи сат након"},
    {"sr-RS", "clock.unit", "мин"},
    {"sr-RS", "clock.order", "Сат се мора укључити након затамњења и пре искључивања."},
    {"sr-RS", "clock_24h.label", "24-часовни сат"},
    {"sv-SE", "title", "Viloläge"},
    {"sv-SE", "enabled.label", "Viloläge"},
    {"sv-SE", "dim.label", "Dimma skärmen efter"},
    {"sv-SE", "off.label", "Stäng av enheten efter"},
    {"sv-SE", "dim.unit", "min"},
    {"sv-SE", "off.unit", "min"},
    {"sv-SE", "off.order", "Enheten måste stängas av senare än skärmen dimmas."},
    {"sv-SE", "clock.label", "Visa klocka efter"},
    {"sv-SE", "clock.unit", "min"},
    {"sv-SE", "clock.order", "Klockan måste starta efter neddimning och före avstängning."},
    {"sv-SE", "clock_24h.label", "24-timmars klocka"},
    {"th-TH", "title", "โหมดพักเครื่อง"},
    {"th-TH", "enabled.label", "โหมดพักเครื่อง"},
    {"th-TH", "dim.label", "หรี่หน้าจอหลังจาก"},
    {"th-TH", "off.label", "ปิดเครื่องหลังจาก"},
    {"th-TH", "dim.unit", "นาที"},
    {"th-TH", "off.unit", "นาที"},
    {"th-TH", "off.order", "เวลาปิดเครื่องต้องมากกว่าเวลาหรี่หน้าจอ"},
    {"th-TH", "clock.label", "แสดงนาฬิกาหลังจาก"},
    {"th-TH", "clock.unit", "นาที"},
    {"th-TH", "clock.order", "นาฬิกาต้องเริ่มหลังจากหรี่หน้าจอและก่อนปิดเครื่อง"},
    {"th-TH", "clock_24h.label", "นาฬิกา 24 ชั่วโมง"},
    {"tr-TR", "title", "Uyku modu"},
    {"tr-TR", "enabled.label", "Uyku modu"},
    {"tr-TR", "dim.label", "Ekranı karartma süresi"},
    {"tr-TR", "off.label", "Kapanma süresi"},
    {"tr-TR", "dim.unit", "dk"},
    {"tr-TR", "off.unit", "dk"},
    {"tr-TR", "off.order", "Kapanma süresi ekranı karartma süresinden uzun olmalıdır."},
    {"tr-TR", "clock.label", "Saati göster"},
    {"tr-TR", "clock.unit", "dk"},
    {"tr-TR", "clock.order", "Saat, ekran karardıktan sonra ve kapanmadan önce başlamalıdır."},
    {"tr-TR", "clock_24h.label", "24 saatlik saat"},
    {"uk-UA", "title", "Режим сну"},
    {"uk-UA", "enabled.label", "Режим сну"},
    {"uk-UA", "dim.label", "Затемнення через"},
    {"uk-UA", "off.label", "Вимкнення через"},
    {"uk-UA", "dim.unit", "хв"},
    {"uk-UA", "off.unit", "хв"},
    {"uk-UA", "off.order", "Час вимкнення має бути більшим за час затемнення."},
    {"uk-UA", "clock.label", "Показувати годинник через"},
    {"uk-UA", "clock.unit", "хв"},
    {"uk-UA", "clock.order", "Годинник має вмикатися після затемнення і до вимкнення."},
    {"uk-UA", "clock_24h.label", "24-годинний формат"},
    {"vi-VN", "title", "Chế độ ngủ"},
    {"vi-VN", "enabled.label", "Chế độ ngủ"},
    {"vi-VN", "dim.label", "Làm mờ màn hình sau"},
    {"vi-VN", "off.label", "Tắt thiết bị sau"},
    {"vi-VN", "dim.unit", "phút"},
    {"vi-VN", "off.unit", "phút"},
    {"vi-VN", "off.order", "Thời gian tắt phải lớn hơn thời gian làm mờ màn hình."},
    {"vi-VN", "clock.label", "Hiển thị đồng hồ sau"},
    {"vi-VN", "clock.unit", "phút"},
    {"vi-VN", "clock.order", "Đồng hồ phải bắt đầu sau khi làm mờ và trước khi tắt nguồn."},
    {"vi-VN", "clock_24h.label", "Đồng hồ 24 giờ"},
    {"zh-CN", "help", "留空沿用板型默认值。填 0 可关闭对应计时。"},
    {"zh-CN", "title", "睡眠模式"},
    {"zh-CN", "enabled.label", "睡眠模式"},
    {"zh-CN", "dim.label", "屏幕变暗时间"},
    {"zh-CN", "off.label", "关机时间"},
    {"zh-CN", "dim.unit", "分钟"},
    {"zh-CN", "off.unit", "分钟"},
    {"zh-CN", "off.order", "关机时间必须大于屏幕变暗时间。"},
    {"zh-CN", "clock.label", "显示时钟"},
    {"zh-CN", "clock.unit", "分钟"},
    {"zh-CN", "clock.order", "时钟必须在变暗之后、关机之前启动。"},
    {"zh-CN", "clock_24h.label", "24 小时制"},
    {"zh-TW", "title", "睡眠模式"},
    {"zh-TW", "enabled.label", "睡眠模式"},
    {"zh-TW", "dim.label", "螢幕變暗時間"},
    {"zh-TW", "off.label", "關機時間"},
    {"zh-TW", "dim.unit", "分鐘"},
    {"zh-TW", "off.unit", "分鐘"},
    {"zh-TW", "off.order", "關機時間必須大於螢幕變暗時間。"},
    {"zh-TW", "clock.label", "顯示時鐘"},
    {"zh-TW", "clock.unit", "分鐘"},
    {"zh-TW", "clock.order", "時鐘必須在變暗之後、關機之前啟動。"},
    {"zh-TW", "clock_24h.label", "24 小時制"},
};

SaveResult StorageError(esp_err_t error) {
    if (error == ESP_OK) {
        return {};
    }
    return {"", "Could not save settings.", "save_failed"};
}

// The released portal compares the returned value with the edited text.
// A placeholder lets Clear submit an empty value without disclosing the saved key.
constexpr char kApiKeyPlaceholder[] = "••••••••";
constexpr Translation kTavilyTranslations[] = {
    {"zh-CN", "api_key.label", "Tavily API 密钥"},
    {"zh-CN", "api_key.help", "填写密钥以启用 Tavily 搜索，清除密钥即可停用。"},
    {"zh-CN", "api_key.invalid", "请输入有效的 Tavily API 密钥，或清空此字段。"},
    {"zh-TW", "api_key.label", "Tavily API 金鑰"},
    {"zh-TW", "api_key.help", "填寫金鑰以啟用 Tavily 搜尋，清除金鑰即可停用。"},
    {"zh-TW", "api_key.invalid", "請輸入有效的 Tavily API 金鑰，或清空此欄位。"},
};
constexpr Translation kFirecrawlTranslations[] = {
    {"zh-CN", "api_key.label", "Firecrawl API 密钥"},
    {"zh-CN", "api_key.help", "填写密钥以启用 Firecrawl 搜索，清除密钥即可停用。"},
    {"zh-CN", "api_key.invalid", "请输入有效的 Firecrawl API 密钥，或清空此字段。"},
    {"zh-TW", "api_key.label", "Firecrawl API 金鑰"},
    {"zh-TW", "api_key.help", "填寫金鑰以啟用 Firecrawl 搜尋，清除金鑰即可停用。"},
    {"zh-TW", "api_key.invalid", "請輸入有效的 Firecrawl API 金鑰，或清空此欄位。"},
};

SaveResult SaveApiKey(const Values& values, esp_err_t (*save)(const std::string&),
                      const char* invalid_message) {
    const auto entry = values.find("api_key");
    if (entry == values.end()) {
        return {};
    }
    const auto& key = std::get<std::string>(entry->second);
    if (key == kApiKeyPlaceholder) {
        return {};
    }
    auto result = save(key);
    if (result == ESP_ERR_INVALID_ARG) {
        return {"api_key", invalid_message, "api_key.invalid"};
    }
    return StorageError(result);
}

SaveResult SaveTavilyKey(const Values& values) {
    return SaveApiKey(values, McpTools::SaveTavilyApiKey,
                      "Enter a valid Tavily API key or clear the field.");
}

SaveResult SaveFirecrawlKey(const Values& values) {
    return SaveApiKey(values, McpTools::SaveFirecrawlApiKey,
                      "Enter a valid Firecrawl API key or clear the field.");
}

SaveResult SaveOta(const Values& values) {
    const auto entry = values.find("ota_url");
    if (entry == values.end()) {
        return {};
    }
    const auto& url = std::get<std::string>(entry->second);
    if (!Ota::IsValidUrl(url)) {
        return {"ota_url", "Enter a valid HTTP(S) URL, or leave this blank.", "ota_url.invalid"};
    }
    nvs_handle_t nvs;
    auto result = nvs_open("wifi", NVS_READWRITE, &nvs);
    if (result == ESP_OK) {
        result = nvs_set_str(nvs, "ota_url", url.c_str());
        if (result == ESP_OK) {
            result = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    return StorageError(result);
}

Value ReadMinutes(Settings& settings, const char* key) {
    const auto value = settings.GetInt(key, -1);
    if (value >= 0 && value <= 1440) {
        return value;
    }
    return nullptr;
}

Values LoadSleep() {
    Settings settings("wifi", false);
    return {{"enabled", settings.GetBool("sleep_mode", true)},
            {"dim", ReadMinutes(settings, "sleep_dim_min")},
            {"clock", ReadMinutes(settings, "clock_min")},
            {"clock_24h", settings.GetBool("clock_24h", true)},
            {"off", ReadMinutes(settings, "sleep_off_min")}};
}

esp_err_t WriteMinutes(nvs_handle_t nvs, const char* key, const Value& value) {
    if (const auto minutes = std::get_if<int32_t>(&value)) {
        return nvs_set_i32(nvs, key, *minutes);
    }
    auto err = nvs_erase_key(nvs, key);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

SaveResult SaveSleep(const Values& submitted) {
    auto values = LoadSleep();
    for (const auto& [key, value] : submitted) {
        values[key] = value;
    }
    const auto dim = std::get_if<int32_t>(&values.at("dim"));
    const auto clock = std::get_if<int32_t>(&values.at("clock"));
    const auto off = std::get_if<int32_t>(&values.at("off"));
    const bool enabled = std::get<bool>(values.at("enabled"));
    if (enabled && dim && off && *dim > 0 && *off > 0 && *off <= *dim) {
        return {"off", "Power off must be later than screen dimming.", "off.order"};
    }
    if (enabled && clock && *clock > 0 &&
        ((dim && *dim > 0 && *clock <= *dim) || (off && *off > 0 && *clock >= *off))) {
        return {"clock", "The clock must start after dimming and before power off.",
                "clock.order"};
    }

    nvs_handle_t nvs;
    auto result = nvs_open("wifi", NVS_READWRITE, &nvs);
    if (result == ESP_OK) {
        if (auto it = submitted.find("enabled"); it != submitted.end()) {
            result = nvs_set_u8(nvs, "sleep_mode", enabled);
        }
        if (enabled && result == ESP_OK && submitted.contains("dim")) {
            result = WriteMinutes(nvs, "sleep_dim_min", values.at("dim"));
        }
        if (enabled && result == ESP_OK && submitted.contains("clock")) {
            result = WriteMinutes(nvs, "clock_min", values.at("clock"));
        }
        if (enabled && result == ESP_OK && submitted.contains("clock_24h")) {
            result = nvs_set_u8(nvs, "clock_24h", std::get<bool>(values.at("clock_24h")));
        }
        if (enabled && result == ESP_OK && submitted.contains("off")) {
            result = WriteMinutes(nvs, "sleep_off_min", values.at("off"));
        }
        if (result == ESP_OK) {
            result = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    return StorageError(result);
}
}  // namespace

namespace {

wifi_config::Group OtaGroup() {
    using namespace wifi_config;
    return {
        .id = "ota",
        .title = "OTA",
        .fields = {{.id = "ota_url", .label = "Custom OTA URL",
                    .help = "Leave blank to use the default OTA server.",
                    .max_length = Ota::kMaxUrlLength}},
        .translations = kOtaTranslations,
        .load = [] {
            Settings settings("wifi", false);
            auto url = settings.GetString("ota_url");
            if (!Ota::IsValidUrl(url)) {
                url.clear();
            }
            return Values{{"ota_url", std::move(url)}};
        },
        .save = SaveOta,
    };
}

wifi_config::Group SleepGroup() {
    using namespace wifi_config;
    return {
        .id = "sleep",
        .title = "Sleep mode",
        .help = "Leave a timer blank to use the board default. Enter 0 to disable that timer.",
        .fields = {
            {.id = "enabled", .type = FieldType::Boolean, .label = "Sleep mode"},
            {.id = "dim", .type = FieldType::Integer, .label = "Screen dim after", .unit = "min",
             .min = 0, .max = 1440, .enabled_by = "enabled"},
            {.id = "clock", .type = FieldType::Integer, .label = "Clock after", .unit = "min",
             .min = 0, .max = 1440, .enabled_by = "enabled"},
            {.id = "off", .type = FieldType::Integer, .label = "Power off after", .unit = "min",
             .min = 0, .max = 1440, .enabled_by = "enabled"},
            {.id = "clock_24h", .type = FieldType::Boolean, .label = "24-hour clock",
             .enabled_by = "enabled"},
        },
        .translations = kSleepTranslations,
        .load = LoadSleep,
        .save = SaveSleep,
    };
}

wifi_config::Group TavilyGroup() {
    using namespace wifi_config;
    return {
        .id = "tavily",
        .title = "Tavily",
        .fields = {{.id = "api_key",
                    .label = "Tavily API Key",
                    .help = "Enter a key to enable Tavily search. Clear the key to disable it.",
                    .max_length = McpTools::kTavilyApiKeyMaxLength,
                    .clearable = true}},
        .translations = kTavilyTranslations,
        .load =
            [] {
                const bool configured = McpTools::HasTavilyApiKey();
                return Values{{"api_key", std::string(configured ? kApiKeyPlaceholder : "")}};
            },
        .save = SaveTavilyKey,
    };
}

wifi_config::Group FirecrawlGroup() {
    using namespace wifi_config;
    return {
        .id = "firecrawl",
        .title = "Firecrawl",
        .fields = {{.id = "api_key",
                    .label = "Firecrawl API Key",
                    .help = "Enter a key to enable Firecrawl search. Clear the key to disable it.",
                    .max_length = McpTools::kFirecrawlApiKeyMaxLength,
                    .clearable = true}},
        .translations = kFirecrawlTranslations,
        .load =
            [] {
                const bool configured = McpTools::HasFirecrawlApiKey();
                return Values{{"api_key", std::string(configured ? kApiKeyPlaceholder : "")}};
            },
        .save = SaveFirecrawlKey,
    };
}

}  // namespace

std::vector<wifi_config::Group> MakeXiaozhiPortalSettings() {
    std::vector<wifi_config::Group> groups;
    groups.reserve(4);
    groups.push_back(OtaGroup());
    groups.push_back(SleepGroup());
    groups.push_back(TavilyGroup());
    groups.push_back(FirecrawlGroup());
    return groups;
}
