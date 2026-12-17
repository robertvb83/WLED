#include "info_provider.h"

const char InfoProvider::_name[] PROGMEM = "InfoProvider";
const char InfoProvider::_enabled[] PROGMEM = "Enable";

static InfoProvider infoProvider;
REGISTER_USERMOD(infoProvider);
static constexpr uint32_t CalendarRetryDelaysSeconds[] = {15, 30, 60, 120, 300};
static constexpr uint8_t CalendarRetryDelayCount = sizeof(CalendarRetryDelaysSeconds) / sizeof(CalendarRetryDelaysSeconds[0]);
// updateCalendar()/updateWeather() are fully synchronous, multi-second HTTP+parse calls; keep them
// out of the first few boot loop ticks so they can't stall handlePresets() while the boot preset
// is still being applied.
static constexpr uint32_t BootFetchGraceMs = 1000;

static void transliterateCalendarUmlauts(String &text)
{
    text.replace("\xC3\x84", "Ae");
    text.replace("\xC3\x96", "Oe");
    text.replace("\xC3\x9C", "Ue");
    text.replace("\xC3\xA4", "ae");
    text.replace("\xC3\xB6", "oe");
    text.replace("\xC3\xBC", "ue");
}

void InfoProvider::setup()
{
    loadBirthdayDefaults();
    um_data = new um_data_t();
    if (!um_data)
        return;

    um_data->u_size = 1;
    um_data->u_type = new um_types_t[1];
    um_data->u_data = new void *[1];
    if (!um_data->u_type || !um_data->u_data)
    {
        delete um_data;
        um_data = nullptr;
        return;
    }
    um_data->u_type[0] = UMT_BYTE_ARR;
    um_data->u_data[0] = &infoData;
    updateBirthday();
    applyCalendarCache();
    renderConfigs();
}

void InfoProvider::loop()
{
    if (!enabled || millis() - lastUpdate < 1000)
        return;

    lastUpdate = millis();
    const bool weatherInitialFetchReady = !weatherFetchRequested || toki.getTimeSource() != TOKI_TS_NONE;
    const uint32_t weatherDelayMs = weatherRetryCount > 0 && weatherRetryCount <= CalendarRetryDelayCount
                                        ? CalendarRetryDelaysSeconds[weatherRetryCount - 1] * 1000U
                                        : (uint32_t)weatherUpdateMinutes * 60000U;
    if (millis() >= BootFetchGraceMs && weatherInitialFetchReady && (weatherFetchRequested || (openWeatherApiKey.length() > 0 && location.length() > 0 && (lastWeatherUpdate == 0 || millis() - lastWeatherUpdate >= weatherDelayMs))))
    {
        weatherFetchRequested = false;
        if (latitude == 0.0f && longitude == 0.0f)
        {
            // resolve the location on this tick and fetch the actual weather on the next one so
            // the two blocking HTTP round-trips can't stack up within a single loop() call
            if (updateLocation())
                weatherFetchRequested = true; // re-arm immediately instead of waiting for weatherDelayMs
            else
            {
                if (weatherRetryCount <= CalendarRetryDelayCount)
                    weatherRetryCount++;
                lastWeatherUpdate = millis();
            }
        }
        else
        {
            const bool weatherSuccess = updateWeather();
            if (weatherSuccess)
                weatherRetryCount = 0;
            else if (weatherRetryCount <= CalendarRetryDelayCount)
                weatherRetryCount++;
            lastWeatherUpdate = millis();
        }
    }
    if (!calendarFetchedOnce && toki.getTimeSource() != TOKI_TS_NONE)
        applyCalendarCache();
    const uint32_t calendarDelayMs = calendarRetryCount > 0 && calendarRetryCount <= CalendarRetryDelayCount
                                         ? CalendarRetryDelaysSeconds[calendarRetryCount - 1] * 1000U
                                         : (uint32_t)calendarUpdateMinutes * 60000U;
    if (millis() >= BootFetchGraceMs && calendarUrl.length() > 0 && toki.getTimeSource() != TOKI_TS_NONE && (lastCalendarUpdate == 0 || millis() - lastCalendarUpdate >= calendarDelayMs))
    {
        if (updateCalendar())
        {
            calendarFetchedOnce = true;
            calendarRetryCount = 0;
        }
        else if (calendarRetryCount <= CalendarRetryDelayCount)
            calendarRetryCount++;
        lastCalendarUpdate = millis();
        char timestamp[24];
        snprintf(timestamp, sizeof(timestamp), "%04d-%02d-%02d %02d:%02d:%02d",
                 year(localTime), month(localTime), day(localTime), hour(localTime), minute(localTime), second(localTime));
        lastCalendarFetch = timestamp;
    }
    updateBirthday();
    renderConfigs();
}

void InfoProvider::connected()
{
    lastWeatherUpdate = 0;
    weatherRetryCount = 0;
    weatherFetchRequested = true;
    lastCalendarUpdate = 0;
    calendarRetryCount = 0;
    calendarFetchedOnce = false;
}

void InfoProvider::appendConfigData()
{
    oappend(F("addInfo('InfoProvider:Enable',1,'<br>Available tags: [temp] [maxTemp] [maxTempPart] [weather] [termin] [birthdayName] [birthdayFull] [birthdayFull0]');"));
    oappend(F("(()=>{const groups={Weather:[['roundTemperature','Round °C'],['location','City'],['country','Country'],['openWeatherApiKey','API key'],['updateMinutes','Refresh (min)'],['debug','Status'],['lastFetch','Last fetched']],Calendar:[['url','iCal URL'],['updateMinutes','Refresh (min)'],['debug','Status'],['cacheSummary','Cached event'],['cacheDay','Cached day'],['cacheMinutes','Event time'],['lastFetch','Last fetched']]};for(const [group,fields] of Object.entries(groups)){const first=d.getElementsByName('InfoProvider:'+group+':'+fields[0][0])[1];if(!first)continue;const section=first.closest('.sec');const heading=[...section.querySelectorAll('p')].find(e=>e.textContent.trim()===group);if(!heading)continue;const table=d.createElement('table');table.style.cssText='width:100%;table-layout:fixed;border-collapse:collapse';const body=table.createTBody();for(const [key,label] of fields){const row=body.insertRow();const labelCell=row.insertCell();const valueCell=row.insertCell();labelCell.textContent=label;labelCell.style.cssText='width:36%;padding:3px 12px 3px 3px;vertical-align:middle;text-align:right';valueCell.style.cssText='padding:3px;text-align:left';const controls=Array.from(d.getElementsByName('InfoProvider:'+group+':'+key));for(const control of controls){if(control.type==='hidden'||control.type==='text'||control.type==='number'||control.type==='checkbox'){valueCell.appendChild(control);if(control.type==='text'){control.style.cssText='width:180px;max-width:100%;box-sizing:border-box;text-align:left';control.setAttribute('aria-label',label)}}}}let node=heading.nextSibling;while(node&&!(node.nodeName==='HR'&&node.classList.contains('sml'))){const next=node.nextSibling;node.remove();node=next}heading.after(table)}})();"));
    oappend(F("(()=>{const first=d.getElementsByName('InfoProvider:Info:Info01')[1];if(!first)return;const section=first.closest('.sec');const heading=[...section.querySelectorAll('p')].find(e=>e.textContent.trim()==='Info');if(!heading)return;const table=d.createElement('table');table.style.cssText='width:100%;table-layout:fixed;border-collapse:collapse';const head=table.createTHead().insertRow();for(const title of ['Config-Key','Text-String','weather color']){const th=d.createElement('th');th.textContent=title;th.style.cssText='text-align:center;padding:4px';head.appendChild(th)}const body=table.createTBody();for(let i=1;i<=8;i++){const row=body.insertRow();const keyCell=row.insertCell();const textCell=row.insertCell();const colorCell=row.insertCell();keyCell.textContent='#Info0'+i;keyCell.style.cssText='padding:3px;white-space:nowrap';textCell.style.padding='3px';colorCell.style.cssText='padding:3px;text-align:center';const textFields=Array.from(d.getElementsByName('InfoProvider:Info:Info0'+i));for(const field of textFields){if(field.type==='hidden'||field.type==='text'){textCell.appendChild(field);if(field.type==='text'){field.style.cssText='width:180px;max-width:100%;text-align:left';field.setAttribute('aria-label','Text string '+i)}}}const colorFields=Array.from(d.getElementsByName('InfoProvider:Info:weatherColor0'+i));for(const field of colorFields){if(field.type==='hidden'||field.type==='checkbox'){colorCell.appendChild(field);if(field.type==='checkbox')field.setAttribute('aria-label','Use weather color for text '+i)}}}let node=heading.nextSibling;while(node&&!(node.nodeName==='HR'&&node.classList.contains('sml'))){const next=node.nextSibling;node.remove();node=next}heading.after(table)})();"));
    oappend(F("(()=>{const first=d.getElementsByName('InfoProvider:Birthdays:BD01')[1];if(!first)return;const section=first.closest('.sec');const heading=[...section.querySelectorAll('p')].find(e=>e.textContent.trim()==='Birthdays');if(!heading)return;const table=d.createElement('table');table.style.cssText='width:100%;table-layout:fixed;border-collapse:collapse';const body=table.createTBody();for(let i=1;i<=32;i++){const key='BD'+String(i).padStart(2,'0');const row=body.insertRow();const labelCell=row.insertCell();const valueCell=row.insertCell();labelCell.textContent=key;labelCell.style.cssText='width:36%;padding:3px 12px 3px 3px;vertical-align:middle;text-align:right';valueCell.style.cssText='padding:3px;text-align:left';const controls=Array.from(d.getElementsByName('InfoProvider:Birthdays:'+key));for(const control of controls){if(control.type==='hidden'||control.type==='text'){valueCell.appendChild(control);if(control.type==='text'){control.style.cssText='width:180px;max-width:100%;box-sizing:border-box;text-align:left';control.setAttribute('aria-label',key)}}}}let node=heading.nextSibling;while(node&&!(node.nodeName==='HR'&&node.classList.contains('sml'))){const next=node.nextSibling;node.remove();node=next}heading.after(table)})();"));
}

static int calendarDaySerial(int yearValue, int monthValue, int dayValue)
{
    int days = 0;
    for (int yearIndex = 2000; yearIndex < yearValue; yearIndex++)
        days += ((yearIndex % 4 == 0 && (yearIndex % 100 != 0 || yearIndex % 400 == 0)) ? 366 : 365);
    static const uint16_t monthDays[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    days += monthDays[monthValue - 1] + dayValue - 1;
    if (monthValue > 2 && (yearValue % 4 == 0 && (yearValue % 100 != 0 || yearValue % 400 == 0)))
        days++;
    return days;
}

static String calendarRuleValue(const String &rule, const char *name)
{
    String key = String(name) + '=';
    int start = rule.indexOf(key);
    if (start < 0)
        return "";
    start += key.length();
    int end = rule.indexOf(';', start);
    return rule.substring(start, end < 0 ? rule.length() : end);
}

static bool calendarDateExcluded(const String &exdates, int yearValue, int monthValue, int dayValue)
{
    char date[9];
    snprintf(date, sizeof(date), "%04d%02d%02d", yearValue, monthValue, dayValue);
    return exdates.indexOf(date) >= 0;
}

static void calendarDateAfter(int yearValue, int monthValue, int dayValue, int offset, int &resultYear, int &resultMonth, int &resultDay)
{
    resultYear = yearValue;
    resultMonth = monthValue;
    resultDay = dayValue;
    while (offset-- > 0)
    {
        resultDay++;
        int daysInMonth = 31;
        if (resultMonth == 4 || resultMonth == 6 || resultMonth == 9 || resultMonth == 11)
            daysInMonth = 30;
        else if (resultMonth == 2)
            daysInMonth = (resultYear % 4 == 0 && (resultYear % 100 != 0 || resultYear % 400 == 0)) ? 29 : 28;
        if (resultDay > daysInMonth)
        {
            resultDay = 1;
            resultMonth++;
            if (resultMonth > 12)
            {
                resultMonth = 1;
                resultYear++;
            }
        }
    }
}

// Matches a BYDAY entry such as "2MO" (second Monday) or "-1SU" (last Sunday). Negative ordinals
// count occurrences from the end of the month, so they need the month's actual length (yearValue
// is needed for the February leap-year check) - previously only positive ordinals were supported,
// since ((dayOfMonth - 1) / 7 + 1) can never equal a negative ordinal.
static bool calendarWeekdayMatches(const String &byDay, int weekdayValue, int yearValue, int monthValue, int dayOfMonth)
{
    if (byDay.length() == 0)
        return true;
    static const char *names[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
    static const uint8_t daysInMonthTable[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool isLeapYear = (yearValue % 4 == 0 && (yearValue % 100 != 0 || yearValue % 400 == 0));
    const int daysInMonth = (monthValue == 2 && isLeapYear) ? 29 : daysInMonthTable[monthValue - 1];
    for (uint8_t index = 0; index < 7; index++)
    {
        if (byDay.indexOf(names[index]) < 0 || weekdayValue != index + 1)
            continue;
        const int position = byDay.indexOf(names[index]);
        if (position == 0)
            return true; // no ordinal prefix - matches every occurrence of this weekday
        const int ordinal = byDay.substring(0, position).toInt();
        if (ordinal > 0 && (dayOfMonth - 1) / 7 + 1 == ordinal)
            return true;
        if (ordinal < 0 && -((daysInMonth - dayOfMonth) / 7 + 1) == ordinal)
            return true;
    }
    return false;
}

static bool calendarOccurrenceMatches(const String &rule, int baseYear, int baseMonth, int baseDay, int yearValue, int monthValue, int dayValue, int weekdayValue, int occurrenceOffset)
{
    if (rule.length() == 0)
        return yearValue == baseYear && monthValue == baseMonth && dayValue == baseDay;
    const String frequency = calendarRuleValue(rule, "FREQ");
    const int interval = max(1L, calendarRuleValue(rule, "INTERVAL").toInt());
    const int baseSerial = calendarDaySerial(baseYear, baseMonth, baseDay);
    const int candidateSerial = calendarDaySerial(yearValue, monthValue, dayValue);
    if (candidateSerial < baseSerial)
        return false;
    const int dayDifference = candidateSerial - baseSerial;
    const String byMonth = calendarRuleValue(rule, "BYMONTH");
    const String byMonthDay = calendarRuleValue(rule, "BYMONTHDAY");
    const String byDay = calendarRuleValue(rule, "BYDAY");
    if (frequency == "DAILY")
        return dayDifference % interval == 0;
    if (frequency == "WEEKLY")
        return dayDifference % (7 * interval) == 0 && calendarWeekdayMatches(byDay, weekdayValue, yearValue, monthValue, dayValue);
    if (frequency == "MONTHLY")
    {
        const int monthDifference = (yearValue - baseYear) * 12 + monthValue - baseMonth;
        if (monthDifference < 0 || monthDifference % interval != 0)
            return false;
        if (byMonthDay.length() > 0)
            return byMonthDay.toInt() == dayValue;
        if (byDay.length() > 0)
            return calendarWeekdayMatches(byDay, weekdayValue, yearValue, monthValue, dayValue);
        return dayValue == baseDay;
    }
    if (frequency == "YEARLY")
    {
        if ((yearValue - baseYear) < 0 || (yearValue - baseYear) % interval != 0)
            return false;
        if (byMonth.length() > 0 && byMonth.toInt() != monthValue)
            return false;
        if (byMonthDay.length() > 0)
            return byMonthDay.toInt() == dayValue;
        return monthValue == baseMonth && dayValue == baseDay;
    }
    return false;
}

// weekday() returns 1=Sunday..7=Saturday; index accordingly for German short names.
static const char *calendarGermanWeekday(uint8_t weekdayValue)
{
    static const char *names[] = {"So", "Mo", "Di", "Mi", "Do", "Fr", "Sa"};
    return names[(weekdayValue - 1) % 7];
}

// Converts a UTC iCal date/time ("Z" suffix) into local wall-clock date/time components,
// so recurrence and "already passed today" checks compare like-for-like against localTime.
static void calendarUtcToLocal(int utcYear, int utcMonth, int utcDay, int utcHour, int utcMinute, int utcSecond,
                                int &localYear, int &localMonth, int &localDay, int &localMinuteOfDay)
{
    tmElements_t tm;
    tm.Year = CalendarYrToTm(utcYear);
    tm.Month = utcMonth;
    tm.Day = utcDay;
    tm.Hour = utcHour;
    tm.Minute = utcMinute;
    tm.Second = utcSecond;
    const time_t utcEpoch = makeTime(tm);
    const long rawOffsetSeconds = (long)localTime - (long)toki.second();
    const long localOffsetSeconds = rawOffsetSeconds >= 0
                                        ? ((rawOffsetSeconds + 30) / 60) * 60
                                        : ((rawOffsetSeconds - 30) / 60) * 60;
    const time_t localEpoch = (time_t)((long)utcEpoch + localOffsetSeconds);
    localYear = year(localEpoch);
    localMonth = month(localEpoch);
    localDay = day(localEpoch);
    localMinuteOfDay = hour(localEpoch) * 60 + minute(localEpoch);
}

// Quick TCP-level reachability probe with a much shorter timeout than the real request, so a dead/
// unreachable host fails fast instead of waiting out the full HTTP timeout. Only checks whether the
// host:port accepts a connection - does not perform a TLS handshake or send any HTTP data.
static bool quickReachabilityCheck(const String &url, uint32_t timeoutMs = 400)
{
    int schemeEnd = url.indexOf(F("://"));
    if (schemeEnd < 0)
        return true; // malformed URL - let the real request handle/report the error
    bool isHttps = url.startsWith(F("https://"));
    int hostStart = schemeEnd + 3;
    int pathStart = url.indexOf('/', hostStart);
    String hostPort = (pathStart < 0) ? url.substring(hostStart) : url.substring(hostStart, pathStart);
    int portSep = hostPort.indexOf(':');
    String host = (portSep < 0) ? hostPort : hostPort.substring(0, portSep);
    uint16_t port = (portSep < 0) ? (isHttps ? 443 : 80) : (uint16_t)hostPort.substring(portSep + 1).toInt();
    if (host.length() == 0)
        return true; // malformed URL - let the real request handle/report the error

    WiFiClient probe;
    probe.setTimeout(timeoutMs);
    bool reachable = probe.connect(host.c_str(), port);
    probe.stop();
    return reachable;
}

// Reads the chunked/plain response body in large blocks instead of one socket byte at a time.
// The previous implementation called stream->read() per byte, which on ESP32 means one lwIP
// recv() round-trip per byte - for a calendar.ics file with thousands of lines this made parsing
// take tens of seconds to minutes. Pulling a whole TCP segment at once and serving subsequent
// byte requests from that local buffer cuts the number of socket reads by roughly bufferSize.
class CalendarByteReader
{
public:
    explicit CalendarByteReader(WiFiClient *streamIn) : stream(streamIn) {}

    // true while there is already-buffered data, or the connection could still deliver more
    bool hasMore() const
    {
        return bufPos < bufLen || stream->connected() || stream->available();
    }

    int readByte()
    {
        if (bufPos >= bufLen && !fill())
            return -1;
        return bufPos < bufLen ? buffer[bufPos++] : -1;
    }

private:
    bool fill()
    {
        const uint32_t deadline = millis() + stream->getTimeout();
        while (stream->connected() && !stream->available())
        {
            if ((int32_t)(millis() - deadline) >= 0)
                return false;
            yield();
        }
        if (!stream->available())
            return false;
        const int bytesRead = stream->read(buffer, sizeof(buffer));
        if (bytesRead <= 0)
        {
            // stream->read() returns int and can be -1 on error/disconnect; bufLen is size_t,
            // so storing a negative value here would silently underflow to a huge "available"
            // count and readByte() would then serve out-of-bounds buffer memory forever.
            bufLen = 0;
            bufPos = 0;
            return false;
        }
        bufLen = (size_t)bytesRead;
        bufPos = 0;
        return true;
    }

    WiFiClient *stream;
    uint8_t buffer[256];
    size_t bufPos = 0;
    size_t bufLen = 0;
};

// http.getStreamPtr() returns the raw, undecoded response body - unlike HTTPClient::getString()/
// writeToStream(), it does NOT strip HTTP/1.1 "chunked" transfer-encoding framing (hex chunk-size
// headers and the CRLF separating chunks). Google always serves generated .ics files chunked, so
// reading the stream as plain text occasionally splits/corrupts a content line that straddles a
// chunk boundary. This decodes just enough of RFC 7230 section 4.1 to recover the real byte stream.
// Both the chunk-size headers and the chunk data are read through the same CalendarByteReader so
// bytes already pulled into its buffer can't be skipped by reading the raw stream separately.
static int calendarNextByte(CalendarByteReader &reader, bool chunked, long &chunkRemaining)
{
    if (chunkRemaining < 0)
        return -1;
    if (!chunked)
        return reader.readByte();

    uint8_t emptyLineRetries = 0;
    while (chunkRemaining == 0)
    {
        if (!reader.hasMore())
        {
            chunkRemaining = -1;
            return -1;
        }
        String sizeLine;
        int c;
        while ((c = reader.readByte()) >= 0 && c != '\n')
            sizeLine += (char)c;
        sizeLine.trim();
        if (sizeLine.length() == 0)
        {
            // A bare CRLF trailing the previous chunk's data is expected and resolves on the
            // very next line. If the stream stalls (connected() stuck true but no more data
            // ever arrives), each retry here costs one fill() timeout; bail out after a few
            // rather than looping - possibly forever - on a dead connection.
            if (++emptyLineRetries > 10)
            {
                chunkRemaining = -1;
                return -1;
            }
            continue;
        }
        emptyLineRetries = 0;
        const int extensionStart = sizeLine.indexOf(';');
        if (extensionStart >= 0)
            sizeLine = sizeLine.substring(0, extensionStart);
        chunkRemaining = strtol(sizeLine.c_str(), nullptr, 16);
        if (chunkRemaining <= 0)
        {
            chunkRemaining = -1; // terminating 0-length chunk: body is complete
            return -1;
        }
    }
    const int c = reader.readByte();
    if (c < 0)
    {
        chunkRemaining = -1;
        return -1;
    }
    chunkRemaining--;
    return c;
}

// readStringUntil('\n') equivalent that transparently decodes chunked transfer-encoding via
// calendarNextByte() above, so the line-based iCal parser below never sees chunk framing.
static String calendarReadLine(CalendarByteReader &reader, bool chunked, long &chunkRemaining)
{
    String line;
    line.reserve(96); // typical iCal content line length; avoids repeated reallocation on append
    for (int c = calendarNextByte(reader, chunked, chunkRemaining); c >= 0; c = calendarNextByte(reader, chunked, chunkRemaining))
    {
        if (c == '\n')
            break;
        line += (char)c;
    }
    return line;
}

bool InfoProvider::updateCalendar()
{
    if (!WLED_CONNECTED)
    {
        calendarDebug = F("Calendar HTTP begin failed");
        return false;
    }
    if (!quickReachabilityCheck(calendarUrl))
    {
        calendarDebug = F("Calendar host unreachable");
        return false;
    }

    WiFiClient client;
    client.setTimeout(3000); // bound the TCP connect phase too, not just HTTPClient's post-connect timeout
    HTTPClient http;
    if (!http.begin(client, calendarUrl))
    {
        calendarDebug = F("Calendar HTTP begin failed");
        return false;
    }
    static const char *calendarHeaderKeys[] = {"Transfer-Encoding"};
    http.collectHeaders(calendarHeaderKeys, 1); // needed to detect chunked encoding below
    http.setTimeout(3000); // was 8000; an unreachable host should not stall the main loop this long
    const int status = http.GET();
    if (status != HTTP_CODE_OK)
    {
        calendarDebug = F("Calendar HTTP ");
        calendarDebug += status;
        http.end();
        return false;
    }
    // Google always serves generated .ics files with "Transfer-Encoding: chunked" and no
    // Content-Length; getStreamPtr() below does not decode that framing, so calendarReadLine()
    // must be told to strip it itself (see calendarNextByte() for details).
    const bool chunked = http.header("Transfer-Encoding").equalsIgnoreCase(F("chunked"));
    long chunkRemaining = 0;

    WiFiClient *stream = http.getStreamPtr();
    if (!stream)
    {
        calendarDebug = F("Calendar stream unavailable");
        http.end();
        return false;
    }
    CalendarByteReader reader(stream);
    size_t responseBytes = 0;
    String eventStart;
    String eventRule;
    String eventExdates;
    String eventSummary;
    String bestEvent;
    String bestSummaryPlain;
    bool bestIsTimed = false;
    uint16_t eventCount = 0;
    uint16_t matchingEventCount = 0;
    int bestDay = 7;
    int bestMinutes = 1441;
    const int todaySerial = calendarDaySerial(year(localTime), month(localTime), day(localTime));

    bool inEvent = false;
    while (chunkRemaining >= 0 && reader.hasMore())
    {
        yield(); // keep WiFi/TCP stack and the watchdog fed - this loop can run for thousands of lines
        String line = calendarReadLine(reader, chunked, chunkRemaining);
        responseBytes += line.length() + 1;
        line.trim();

        if (line == F("BEGIN:VEVENT"))
        {
            eventCount++;
            inEvent = true;
            eventStart = "";
            eventRule = "";
            eventExdates = "";
            eventSummary = "";
        }
        else if (inEvent && line.startsWith(F("DTSTART")))
            eventStart = line.substring(line.indexOf(':') + 1);
        else if (inEvent && line.startsWith(F("RRULE:")))
            eventRule = line.substring(6);
        else if (inEvent && line.startsWith(F("EXDATE")))
            eventExdates += line.substring(line.indexOf(':') + 1);
        else if (inEvent && line.startsWith(F("SUMMARY:")))
        {
            eventSummary = line.substring(8);
            transliterateCalendarUmlauts(eventSummary);
        }
        else if (inEvent && line == F("END:VEVENT"))
        {
            inEvent = false;
            if (eventStart.length() < 8 || eventSummary.length() == 0)
                continue;
            int eventYear = eventStart.substring(0, 4).toInt();
            int eventMonth = eventStart.substring(4, 6).toInt();
            int eventDay = eventStart.substring(6, 8).toInt();
            int eventMinutes = 0;
            const bool isTimed = eventStart.length() >= 13 && eventStart[8] == 'T';
            // Google iCal exports timed events in UTC ("...Z"); convert to local wall-clock
            // time before comparing against localTime, otherwise the timezone offset makes
            // "still upcoming today" events look like they already passed (or vice versa).
            const bool isUtc = isTimed && eventStart.endsWith("Z");
            if (isTimed)
            {
                const int utcHour = eventStart.substring(9, 11).toInt();
                const int utcMinute = eventStart.substring(11, 13).toInt();
                if (isUtc)
                {
                    const int utcSecond = eventStart.length() >= 15 ? eventStart.substring(13, 15).toInt() : 0;
                    calendarUtcToLocal(eventYear, eventMonth, eventDay, utcHour, utcMinute, utcSecond,
                                       eventYear, eventMonth, eventDay, eventMinutes);
                }
                else
                    eventMinutes = utcHour * 60 + utcMinute;
            }
            const int currentMinutes = hour(localTime) * 60 + minute(localTime);

            int dayOffset = -1;
            int candidateYear = year(localTime);
            int candidateMonth = month(localTime);
            int candidateDay = day(localTime);
            for (uint8_t offset = 0; offset <= 6; offset++)
            {
                int testYear, testMonth, testDay;
                calendarDateAfter(candidateYear, candidateMonth, candidateDay, offset, testYear, testMonth, testDay);
                int testWeekday = (weekday(localTime) - 1 + offset) % 7 + 1;
                if (calendarDateExcluded(eventExdates, testYear, testMonth, testDay))
                    continue;
                if (!calendarOccurrenceMatches(eventRule, eventYear, eventMonth, eventDay, testYear, testMonth, testDay, testWeekday, offset))
                    continue;
                if (offset == 0 && isTimed && eventMinutes < currentMinutes)
                    continue;
                const String until = calendarRuleValue(eventRule, "UNTIL");
                if (until.length() >= 8 && calendarDaySerial(testYear, testMonth, testDay) > calendarDaySerial(until.substring(0, 4).toInt(), until.substring(4, 6).toInt(), until.substring(6, 8).toInt()))
                    continue;
                dayOffset = offset;
                break;
            }
            if (dayOffset < 0)
                continue;
            matchingEventCount++;
            // TODO: add a separate template tag listing all-day events within the lookahead
            // window (currently only nextCalendarEvent/[termin] is exposed).
            // All-day events carry eventMinutes==0, so without this they'd always outrank a
            // same-day timed event; sort all-day events after any still-upcoming timed one.
            const int sortMinutes = isTimed ? eventMinutes : 1440;
            if (dayOffset < bestDay || (dayOffset == bestDay && sortMinutes < bestMinutes))
            {
                bestDay = dayOffset;
                bestMinutes = sortMinutes;
                bestEvent = eventSummary;
                bestSummaryPlain = eventSummary;
                bestIsTimed = isTimed;
                if (isTimed)
                    bestEvent = String(eventMinutes / 60) + ':' + (eventMinutes % 60 < 10 ? "0" : "") + String(eventMinutes % 60) + ' ' + bestEvent;
            }
        }
    }
    http.end();

    if (bestEvent.length() == 0)
    {
        nextCalendarEvent = "";
        calendarDebug = F("HTTP 200 bytes=");
        calendarDebug += responseBytes;
        calendarDebug += F(" events=");
        calendarDebug += eventCount;
        calendarDebug += F(" matches=");
        calendarDebug += matchingEventCount;
        calendarDebug += F(" no event within 6 days");
        return true;
    }
    String prefix = bestDay == 0 ? F("Heute") : (bestDay == 1 ? F("Morgen") : String(calendarGermanWeekday((weekday(localTime) + bestDay - 1) % 7 + 1)));
    nextCalendarEvent = prefix + ' ' + bestEvent;
    // Cache the absolute occurrence so it can be shown immediately on next boot, before the
    // first fetch/parse of the (potentially large) ics file has completed.
    calendarCacheDaySerial = todaySerial + bestDay;
    calendarCacheMinutes = bestIsTimed ? (int16_t)bestMinutes : (int16_t)-1;
    calendarCacheSummary = bestSummaryPlain;
    calendarDebug = F("HTTP 200 bytes=");
    calendarDebug += responseBytes;
    calendarDebug += F(" events=");
    calendarDebug += eventCount;
    calendarDebug += F(" matches=");
    calendarDebug += matchingEventCount;
    calendarDebug += F(" result=");
    calendarDebug += nextCalendarEvent;
    return true;
}

// Reconstructs [termin] from the last persisted cache so an event is shown right after boot,
// before WiFi/NTP are ready and the first ics fetch+parse (which can take a while) completes.
void InfoProvider::applyCalendarCache()
{
    if (toki.getTimeSource() == TOKI_TS_NONE || calendarCacheDaySerial < 0 || calendarCacheSummary.length() == 0)
        return;
    const int todaySerial = calendarDaySerial(year(localTime), month(localTime), day(localTime));
    const int dayOffset = calendarCacheDaySerial - todaySerial;
    if (dayOffset < 0 || dayOffset > 6)
    {
        nextCalendarEvent = "";
        return;
    }
    const bool isTimed = calendarCacheMinutes >= 0;
    if (dayOffset == 0 && isTimed && calendarCacheMinutes < hour(localTime) * 60 + minute(localTime))
    {
        nextCalendarEvent = "";
        return;
    }
    String prefix = dayOffset == 0 ? F("Heute") : (dayOffset == 1 ? F("Morgen") : String(calendarGermanWeekday((weekday(localTime) + dayOffset - 1) % 7 + 1)));
    String event = calendarCacheSummary;
    transliterateCalendarUmlauts(event);
    if (isTimed)
        event = String(calendarCacheMinutes / 60) + ':' + (calendarCacheMinutes % 60 < 10 ? "0" : "") + String(calendarCacheMinutes % 60) + ' ' + event;
    nextCalendarEvent = prefix + ' ' + event;
}

uint32_t InfoProvider::getWeatherColor() const
{
    if (weather.indexOf(F("thunder")) >= 0)
        return RGBW32(255, 0, 0, 0);
    if (weather.indexOf(F("snow")) >= 0)
        return RGBW32(255, 255, 255, 0);
    if (weather.indexOf(F("storm")) >= 0 || weather.indexOf(F("squall")) >= 0 || weather.indexOf(F("tornado")) >= 0)
        return RGBW32(255, 255, 0, 0);
    if (weather.indexOf(F("rain")) >= 0 || weather.indexOf(F("drizzle")) >= 0)
        return weather.indexOf(F("light")) >= 0 ? RGBW32(80, 190, 255, 0) : RGBW32(0, 80, 255, 0);
    if (weather.indexOf(F("clear")) >= 0)
        return RGBW32(0, 255, 0, 0);
    return RGBW32(128, 128, 128, 0);
}

bool InfoProvider::updateLocation()
{
    if (!WLED_CONNECTED || location.length() == 0 || country.length() == 0 || openWeatherApiKey.length() == 0)
        return false;

    String url = F("http://api.openweathermap.org/geo/1.0/direct?q=");
    url += location;
    url += ',';
    url += country;
    url += F("&limit=1&appid=");
    url += openWeatherApiKey;

    if (!quickReachabilityCheck(url))
    {
        weatherDebug = F("Geocoding host unreachable");
        return false;
    }
    yield(); // let the WiFi stack and idle task run before the blocking HTTP request below

    WiFiClient client;
    client.setTimeout(3000); // bound the TCP connect phase too, not just HTTPClient's post-connect timeout
    HTTPClient http;
    if (!http.begin(client, url))
    {
        weatherDebug = F("Geocoding HTTP begin failed");
        return false;
    }
    http.setTimeout(3000); // was 5000; an unreachable host should not stall the main loop this long
    const int status = http.GET();
    yield(); // the GET above can block for up to setTimeout(); yield before the JSON parsing below
    bool success = false;
    String response;
    if (status == HTTP_CODE_OK)
    {
        response = http.getString();
        DynamicJsonDocument document(1024);
        DeserializationError error = deserializeJson(document, response);
        if (!error && document.is<JsonArray>() && document[0])
        {
            latitude = document[0]["lat"] | 0.0f;
            longitude = document[0]["lon"] | 0.0f;
            success = latitude != 0.0f || longitude != 0.0f;
        }
    }
    http.end();
    weatherDebug = success ? F("Geocoded: ") : F("Geocoding HTTP ");
    if (!success)
    {
        weatherDebug += status;
        if (response.length() > 0 && response.length() < 160)
        {
            weatherDebug += ' ';
            weatherDebug += response;
        }
    }
    if (success)
    {
        weatherDebug += String(latitude, 5);
        weatherDebug += ',';
        weatherDebug += String(longitude, 5);
    }
    return success;
}

bool InfoProvider::updateWeather()
{
    if (!WLED_CONNECTED || (latitude == 0.0f && longitude == 0.0f) || openWeatherApiKey.length() == 0)
        return false;

    WiFiClient client;
    client.setTimeout(3000); // bound the TCP connect phase too, not just HTTPClient's post-connect timeout
    HTTPClient http;
    String locationQuery = location;
    locationQuery += ',';
    locationQuery += country;
    String baseUrl = F("http://api.openweathermap.org/data/2.5/");
    String currentUrl = baseUrl + F("weather?q=") + locationQuery + F("&units=metric&appid=") + openWeatherApiKey;
    String forecastUrl = baseUrl + F("forecast?q=") + locationQuery + F("&units=metric&appid=") + openWeatherApiKey;

    if (!quickReachabilityCheck(currentUrl)) // both URLs share the same host, one probe covers both
    {
        weatherDebug = F("Weather host unreachable");
        return false;
    }
    yield(); // let the WiFi stack and idle task run before the two blocking HTTP requests below

    String currentResponse;
    String forecastResponse;
    int currentStatus = -1;
    int forecastStatus = -1;
    if (http.begin(client, currentUrl))
    {
        http.setTimeout(3000); // was 5000; an unreachable host should not stall the main loop this long
        currentStatus = http.GET();
        if (currentStatus == HTTP_CODE_OK)
            currentResponse = http.getString();
        http.end();
    }
    yield(); // give the stack a chance to breathe between the two sequential requests
    if (http.begin(client, forecastUrl))
    {
        http.setTimeout(3000); // was 5000; an unreachable host should not stall the main loop this long
        forecastStatus = http.GET();
        if (forecastStatus == HTTP_CODE_OK)
            forecastResponse = http.getString();
        http.end();
    }

    bool success = false;
    bool currentParsed = false;
    bool forecastParsed = false;
    String currentErrorText;
    String forecastErrorText;
    DynamicJsonDocument currentDocument(4096);
    DynamicJsonDocument forecastDocument(8192);

    if (currentStatus == HTTP_CODE_OK && currentResponse.length() <= 8192)
    {
        DeserializationError error = deserializeJson(currentDocument, currentResponse);
        if (!error)
            currentParsed = true;
        else
            currentErrorText = error.c_str();
    }
    else
        currentErrorText = F("HTTP status or response too large");

    if (forecastStatus == HTTP_CODE_OK && forecastResponse.length() <= 32768)
    {
        // Only extract dt/temp_max per entry; parsing the full response overflows a small
        // buffer and can fail with NoMemory even though the request itself succeeded.
        StaticJsonDocument<128> forecastFilter;
        JsonObject itemFilter = forecastFilter.createNestedArray("list").createNestedObject();
        itemFilter["dt"] = true;
        itemFilter["main"]["temp_max"] = true;
        DeserializationError error = deserializeJson(forecastDocument, forecastResponse, DeserializationOption::Filter(forecastFilter));
        if (!error)
            forecastParsed = true;
        else
            forecastErrorText = error.c_str();
    }
    else
        forecastErrorText = F("HTTP status or response too large");

    bool currentTemperatureValid = false;
    float currentTemperatureValue = 0.0f;
    float forecastMaxTemperature = -1000.0f;
    uint8_t matchingForecasts = 0;
    if (currentParsed)
    {
        JsonObject current = currentDocument.as<JsonObject>();
        if (!current["main"]["temp"].isNull())
        {
            currentTemperatureValue = current["main"]["temp"].as<float>();
            currentTemperature = roundTemperature ? String(static_cast<int>(roundf(currentTemperatureValue))) : String(currentTemperatureValue, 1);
            currentTemperatureValid = true;
        }
        const char *description = current["weather"][0]["description"] | "";
        if (description[0] != '\0')
            weather = description;
        if (currentTemperatureValid)
        {
            const int64_t timezoneOffset = current["timezone"] | 0;
            const int64_t currentAdjusted = (current["dt"] | 0) + timezoneOffset;
            const int64_t currentDay = currentAdjusted / 86400;
            if (dailyHighDay != currentDay)
            {
                dailyHighTemperature = "";
                dailyHighDay = currentDay;
            }
            if (forecastParsed)
            {
                float maxTemperature = currentTemperatureValue;
                for (JsonObject item : forecastDocument["list"].as<JsonArray>())
                {
                    const int64_t itemAdjusted = (item["dt"] | 0) + timezoneOffset;
                    if (itemAdjusted / 86400 != currentDay)
                        continue;
                    if (itemAdjusted < currentAdjusted)
                        continue; // forecast slot for today has already passed
                    const float candidate = item["main"]["temp_max"] | -1000.0f;
                    if (candidate <= -999.0f)
                        continue;
                    matchingForecasts++;
                    if (candidate > forecastMaxTemperature)
                        forecastMaxTemperature = candidate;
                    if (candidate > maxTemperature)
                        maxTemperature = candidate;
                }
                if (matchingForecasts > 0)
                {
                    dailyHighTemperature = roundTemperature ? String(static_cast<int>(roundf(maxTemperature))) : String(maxTemperature, 1);
                }
                else
                {
                    dailyHighTemperature = ""; // no warmer forecast still ahead today
                }
            }
        }
    }
    // A parsed forecast with no remaining warmer slot today (e.g. late evening) is still success.
    success = currentTemperatureValid && weather.length() > 0 && forecastParsed;
    weatherDebug = F("Weather current=");
    weatherDebug += currentStatus;
    weatherDebug += currentParsed ? F(" OK") : currentErrorText;
    weatherDebug += F(" forecast=");
    weatherDebug += forecastStatus;
    if (forecastParsed)
    {
        weatherDebug += F(" OK matches=");
        weatherDebug += matchingForecasts;
        weatherDebug += F(" maxT=");
        weatherDebug += matchingForecasts > 0 ? String(forecastMaxTemperature, 2) : String(F("none"));
    }
    else
    {
        weatherDebug += ' ';
        weatherDebug += forecastErrorText;
    }
    if (success)
    {
        weatherDebug = F("OK ");
        weatherDebug += locationQuery;
        weatherDebug += F(" temp=");
        weatherDebug += currentTemperature;
        weatherDebug += F(" max=");
        weatherDebug += dailyHighTemperature;
        weatherDebug += F(" weather=");
        weatherDebug += weather;
        weatherDebug += F(" forecast matches=");
        weatherDebug += matchingForecasts;
        weatherDebug += F(" maxT=");
        if (matchingForecasts > 0)
            weatherDebug += String(forecastMaxTemperature, 2);
    }
    if (toki.getTimeSource() != TOKI_TS_NONE)
    {
        char timestamp[24];
        snprintf(timestamp, sizeof(timestamp), "%04d-%02d-%02d %02d:%02d:%02d",
                 year(localTime), month(localTime), day(localTime), hour(localTime), minute(localTime), second(localTime));
        lastWeatherFetch = timestamp;
    }
    return success;
}

void InfoProvider::fetchWeatherNow()
{
    latitude = 0.0f;
    longitude = 0.0f;
    if (updateLocation())
    {
        if (updateWeather())
            weatherRetryCount = 0;
        else if (weatherRetryCount <= CalendarRetryDelayCount)
            weatherRetryCount++;
    }
    else if (weatherRetryCount <= CalendarRetryDelayCount)
        weatherRetryCount++;
    lastWeatherUpdate = millis();
}

void InfoProvider::readFromJsonState(JsonObject &root)
{
    JsonObject top = root[FPSTR(_name)];
    if (!top.isNull() && (top["fetch"] | false))
        weatherFetchRequested = true;
}

String InfoProvider::renderTemplate(const String &source) const
{
    String rendered = source;
    rendered.replace("[temp]", currentTemperature);
    String maxTemperaturePart;
    if (dailyHighTemperature.length() > 0 && currentTemperature.toFloat() < dailyHighTemperature.toFloat())
    {
        maxTemperaturePart = ">";
        maxTemperaturePart += dailyHighTemperature;
    }
    rendered.replace("[maxTempPart]", maxTemperaturePart);
    if (dailyHighTemperature.length() == 0)
    {
        rendered.replace(" > [maxTemp]", "");
        rendered.replace(">[maxTemp]", "");
    }
    rendered.replace("[maxTemp]", dailyHighTemperature);
    rendered.replace("[weather]", weather);
    rendered.replace("[max]", dailyHighTemperature);
    rendered.replace("[wetter]", weather);
    rendered.replace("[termin]", nextCalendarEvent);
    if (birthdayName.length() == 0)
        rendered.replace(" [birthdayName]", "");
    rendered.replace("[birthdayName]", birthdayName);
    rendered.replace("[birthdayFull0]", birthdayFullZero);
    rendered.replace("[birthdayFull]", birthdayFull);
    rendered.replace("[current temperature]", currentTemperature);
    rendered.replace("[daily high temperature]", dailyHighTemperature);
    rendered.replace("[weather]", weather);
    rendered.replace("[next calendar event]", nextCalendarEvent);
    return renderWledTokens(rendered);
}

String InfoProvider::renderWledTokens(const String &source) const
{
    String result;
    result.reserve(source.length() + 16);
    char sec[5];
    int amPmHour = hour(localTime);
    bool isAm = true;
    if (useAMPM)
    {
        if (amPmHour > 11)
        {
            amPmHour -= 12;
            isAm = false;
        }
        if (amPmHour == 0)
            amPmHour = 12;
        sprintf_P(sec, PSTR(" %2s"), (isAm ? "AM" : "PM"));
    }
    else
    {
        sprintf_P(sec, PSTR(":%02d"), second(localTime));
    }

    for (size_t position = 0; position < source.length();)
    {
        if (source[position] != '#')
        {
            result += source[position++];
            continue;
        }

        char token[7];
        size_t tokenLength = 0;
        while (tokenLength < 6 && position + tokenLength < source.length())
        {
            token[tokenLength] = std::toupper(source[position + tokenLength]);
            tokenLength++;
        }
        token[tokenLength] = '\0';

        bool zero = false;
        size_t advance = 1;
        char value[32] = {0};
        if (!strncmp_P(token, PSTR("#DATE"), 5))
        {
            sprintf_P(value, zero ? PSTR("%02d.%02d.%04d") : PSTR("%d.%d.%d"), day(localTime), month(localTime), year(localTime));
            advance = 5;
        }
        else if (!strncmp_P(token, PSTR("#DDMM"), 5))
        {
            zero = token[5] == '0';
            sprintf_P(value, zero ? PSTR("%02d.%02d") : PSTR("%d.%d"), day(localTime), month(localTime));
            advance = zero ? 6 : 5;
        }
        else if (!strncmp_P(token, PSTR("#MMDD"), 5))
        {
            zero = token[5] == '0';
            sprintf_P(value, zero ? PSTR("%02d/%02d") : PSTR("%d/%d"), month(localTime), day(localTime));
            advance = zero ? 6 : 5;
        }
        else if (!strncmp_P(token, PSTR("#TIME"), 5))
        {
            sprintf_P(value, PSTR("%2d:%02d%s"), amPmHour, minute(localTime), sec);
            advance = 5;
        }
        else if (!strncmp_P(token, PSTR("#HHMM"), 5))
        {
            sprintf_P(value, PSTR("%d:%02d"), amPmHour, minute(localTime));
            advance = 5;
        }
        else if (!strncmp_P(token, PSTR("#YYYY"), 5))
        {
            sprintf_P(value, PSTR("%04d"), year(localTime));
            advance = 5;
        }
        else if (!strncmp_P(token, PSTR("#MONL"), 5))
        {
            snprintf(value, sizeof(value), "%s", monthStr(month(localTime)));
            advance = 5;
        }
        else if (!strncmp_P(token, PSTR("#DDDD"), 5))
        {
            snprintf(value, sizeof(value), "%s", dayStr(weekday(localTime)));
            advance = 5;
        }
        else if (!strncmp_P(token, PSTR("#MON"), 4))
        {
            snprintf(value, sizeof(value), "%s", monthShortStr(month(localTime)));
            advance = 4;
        }
        else if (!strncmp_P(token, PSTR("#DAY"), 4))
        {
            snprintf(value, sizeof(value), "%s", dayShortStr(weekday(localTime)));
            advance = 4;
        }
        else if (!strncmp_P(token, PSTR("#YY"), 3))
        {
            sprintf_P(value, PSTR("%02d"), year(localTime) % 100);
            advance = 3;
        }
        else if (!strncmp_P(token, PSTR("#HH"), 3))
        {
            zero = token[3] == '0';
            sprintf_P(value, zero ? PSTR("%02d") : PSTR("%d"), amPmHour);
            advance = zero ? 4 : 3;
        }
        else if (!strncmp_P(token, PSTR("#MM"), 3))
        {
            zero = token[3] == '0';
            sprintf_P(value, zero ? PSTR("%02d") : PSTR("%d"), month(localTime));
            advance = zero ? 4 : 3;
        }
        else if (!strncmp_P(token, PSTR("#SS"), 3))
        {
            zero = token[3] == '0';
            sprintf_P(value, zero ? PSTR("%02d") : PSTR("%d"), second(localTime));
            advance = zero ? 4 : 3;
        }
        else if (!strncmp_P(token, PSTR("#MO"), 3))
        {
            zero = token[3] == '0';
            sprintf_P(value, zero ? PSTR("%02d") : PSTR("%d"), month(localTime));
            advance = zero ? 4 : 3;
        }
        else if (!strncmp_P(token, PSTR("#DD"), 3))
        {
            zero = token[3] == '0';
            sprintf_P(value, zero ? PSTR("%02d") : PSTR("%d"), day(localTime));
            advance = zero ? 4 : 3;
        }

        if (value[0] != '\0')
            result += value;
        else
        {
            result += source[position];
            advance = 1;
        }
        position += advance;
    }
    return result;
}

void InfoProvider::updateBirthday()
{
    birthdayName = "";
    for (uint8_t index = 0; index < BirthdaySlots; index++)
    {
        const int separator = birthdays[index].indexOf('|');
        if (separator < 0)
            continue;
        const int dateSeparator = birthdays[index].indexOf('.');
        if (dateSeparator <= 0 || dateSeparator >= separator)
            continue;
        const uint8_t entryDay = birthdays[index].substring(0, dateSeparator).toInt();
        const uint8_t entryMonth = birthdays[index].substring(dateSeparator + 1, separator).toInt();
        if (entryDay == day(localTime) && entryMonth == month(localTime))
        {
            if (birthdayName.length() > 0)
                birthdayName += F(" & ");
            birthdayName += birthdays[index].substring(separator + 1);
        }
    }

    char date[8];
    char dateZero[8];
    snprintf(date, sizeof(date), "%u.%u.", day(localTime), month(localTime));
    snprintf(dateZero, sizeof(dateZero), "%02u.%02u.", day(localTime), month(localTime));
    birthdayFull = date;
    birthdayFullZero = dateZero;
    if (birthdayName.length() > 0)
    {
        birthdayFull += ' ';
        birthdayFull += birthdayName;
        birthdayFullZero += ' ';
        birthdayFullZero += birthdayName;
    }
}

void InfoProvider::loadBirthdayDefaults()
{
    if (birthdayDefaultsLoaded)
        return;
    birthdayDefaultsLoaded = true;
    for (uint8_t index = 0; index < INFO_PROVIDER_BIRTHDAY_DEFAULT_COUNT && index < BirthdaySlots; index++)
    {
        const InfoProviderBirthdayDefault &entry = INFO_PROVIDER_BIRTHDAY_DEFAULTS[index];
        char value[WLED_MAX_SEGNAME_LEN + 1];
        snprintf(value, sizeof(value), "%02u.%02u|%s", entry.day, entry.month, entry.name);
        birthdays[index] = value;
    }
}

bool InfoProvider::getUMData(um_data_t **data)
{
    if (!enabled || !um_data || !data)
        return false;
    *data = um_data;
    return true;
}

void InfoProvider::copyToBuffer(char *destination, size_t capacity, const String &value)
{
    if (capacity == 0)
        return;
    size_t length = value.length();
    if (length >= capacity)
        length = capacity - 1;
    memcpy(destination, value.c_str(), length);
    destination[length] = '\0';
}

void InfoProvider::renderConfigs()
{
    const uint32_t weatherColor = getWeatherColor();
    for (uint8_t index = 0; index < 8; index++)
    {
        String rendered = renderTemplate(configs[index]);
        copyToBuffer(infoData.text[index], sizeof(infoData.text[index]), rendered);
        infoData.valid[index] = enabled && rendered.length() > 0;
        infoData.color[index] = weatherColors[index] ? weatherColor : 0;
    }
}

bool InfoProvider::readFromConfig(JsonObject &root)
{
    loadBirthdayDefaults();
    JsonObject top = root[FPSTR(_name)];
    JsonObject weatherSettings = top["Weather"];
    JsonObject calendarSettings = top["Calendar"];
    JsonObject infoSettings = top["Info"];
    JsonObject birthdaySettings = top["Birthdays"];
    bool complete = !top.isNull();
    enabled = top[FPSTR(_enabled)] | enabled;
    location = weatherSettings["location"] | (top["location"] | location);
    country = weatherSettings["country"] | (top["country"] | country);
    latitude = 0.0f;
    longitude = 0.0f;
    openWeatherApiKey = weatherSettings["openWeatherApiKey"] | (top["openWeatherApiKey"] | openWeatherApiKey);
    calendarUrl = calendarSettings["url"] | (top["calendarUrl"] | calendarUrl);
    calendarUpdateMinutes = calendarSettings["updateMinutes"] | (top["calendarUpdateMinutes"] | calendarUpdateMinutes);
    lastCalendarFetch = calendarSettings["lastFetch"] | lastCalendarFetch;
    calendarDebug = calendarSettings["debug"] | (top["calendarDebug"] | calendarDebug);
    calendarCacheSummary = calendarSettings["cacheSummary"] | (top["calendarCacheSummary"] | calendarCacheSummary);
    calendarCacheDaySerial = calendarSettings["cacheDay"] | (top["calendarCacheDay"] | calendarCacheDaySerial);
    calendarCacheMinutes = calendarSettings["cacheMinutes"] | (top["calendarCacheMinutes"] | calendarCacheMinutes);
    weatherUpdateMinutes = weatherSettings["updateMinutes"] | (top["weatherUpdateMinutes"] | weatherUpdateMinutes);
    roundTemperature = weatherSettings["roundTemperature"] | (top["roundTemperature"] | roundTemperature);
    lastWeatherFetch = weatherSettings["lastFetch"] | (top["lastWeatherFetch"] | lastWeatherFetch);
    weatherUpdateMinutes = constrain(weatherUpdateMinutes, (uint16_t)1, (uint16_t)1440);
    calendarUpdateMinutes = constrain(calendarUpdateMinutes, (uint16_t)1, (uint16_t)1440);
    lastWeatherUpdate = 0;
    weatherRetryCount = 0;
    lastCalendarUpdate = 0;
    calendarRetryCount = 0;
    calendarFetchedOnce = false;
    weatherFetchRequested = true;
    if ((weatherSettings["location"].isNull() && top["location"].isNull()) ||
        (weatherSettings["country"].isNull() && top["country"].isNull()) ||
        (weatherSettings["openWeatherApiKey"].isNull() && top["openWeatherApiKey"].isNull()) ||
        (weatherSettings["updateMinutes"].isNull() && top["weatherUpdateMinutes"].isNull()) ||
        (weatherSettings["roundTemperature"].isNull() && top["roundTemperature"].isNull()))
        complete = false;
    for (uint8_t index = 0; index < 8; index++)
    {
        char key[9];
        char legacyKey[9];
        snprintf(key, sizeof(key), "Info%02u", index + 1);
        snprintf(legacyKey, sizeof(legacyKey), "config%02u", index + 1);
        if (infoSettings[key].isNull() && top[legacyKey].isNull())
            complete = false;
        configs[index] = infoSettings[key] | (top[legacyKey] | configs[index]);
        if (configs[index].length() > WLED_MAX_SEGNAME_LEN)
            configs[index].remove(WLED_MAX_SEGNAME_LEN);
        char colorKey[15];
        snprintf(colorKey, sizeof(colorKey), "weatherColor%02u", index + 1);
        weatherColors[index] = infoSettings[colorKey] | (top[colorKey] | weatherColors[index]);
        if (infoSettings[colorKey].isNull() && top[colorKey].isNull())
            complete = false;
    }
    for (uint8_t index = 0; index < BirthdaySlots; index++)
    {
        char key[13];
        char legacyKey[13];
        snprintf(key, sizeof(key), "BD%02u", index + 1);
        snprintf(legacyKey, sizeof(legacyKey), "birthday%02u", index + 1);
        if (birthdaySettings[key].isNull() && top[key].isNull() && top[legacyKey].isNull())
            complete = false;
        birthdays[index] = birthdaySettings[key] | (top[key] | (top[legacyKey] | birthdays[index]));
        if (birthdays[index].length() > WLED_MAX_SEGNAME_LEN)
            birthdays[index].remove(WLED_MAX_SEGNAME_LEN);
    }
    updateBirthday();
    renderConfigs();
    return complete;
}

void InfoProvider::addToConfig(JsonObject &root)
{
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
    JsonObject weatherSettings = top.createNestedObject("Weather");
    weatherSettings["location"] = location;
    weatherSettings["country"] = country;
    weatherSettings["openWeatherApiKey"] = openWeatherApiKey;
    weatherSettings["updateMinutes"] = weatherUpdateMinutes;
    weatherSettings["roundTemperature"] = roundTemperature;
    weatherSettings["debug"] = weatherDebug;
    weatherSettings["lastFetch"] = lastWeatherFetch;
    JsonObject calendarSettings = top.createNestedObject("Calendar");
    calendarSettings["url"] = calendarUrl;
    calendarSettings["updateMinutes"] = calendarUpdateMinutes;
    calendarSettings["lastFetch"] = lastCalendarFetch;
    calendarSettings["debug"] = calendarDebug;
    calendarSettings["cacheSummary"] = calendarCacheSummary;
    calendarSettings["cacheDay"] = calendarCacheDaySerial;
    calendarSettings["cacheMinutes"] = calendarCacheMinutes;
    JsonObject infoSettings = top.createNestedObject("Info");
    JsonObject birthdaySettings = top.createNestedObject("Birthdays");
    for (uint8_t index = 0; index < 8; index++)
    {
        char key[9];
        snprintf(key, sizeof(key), "Info%02u", index + 1);
        infoSettings[key] = configs[index];
        char colorKey[15];
        snprintf(colorKey, sizeof(colorKey), "weatherColor%02u", index + 1);
        infoSettings[colorKey] = weatherColors[index];
    }
    for (uint8_t index = 0; index < BirthdaySlots; index++)
    {
        char key[13];
        snprintf(key, sizeof(key), "BD%02u", index + 1);
        birthdaySettings[key] = birthdays[index];
    }
}
