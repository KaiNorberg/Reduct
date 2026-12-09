#include <reduct/char.h>
#include <reduct/defs.h>
#include <reduct/number.h>

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

REDUCT_API bool reduct_number_parse(const char* str, size_t len, double* value)
{
    assert(str != NULL);
    assert(value != NULL);

    if (len == 0 || len >= REDUCT_NUMBER_MAX_LENGTH)
    {
        return false;
    }

    const char* p = str;
    const char* end = p + len;
    const char* start = p;
    bool negative = false;

    if (p < end && (*p == '+' || *p == '-'))
    {
        negative = *p == '-';
        p++;
    }

    if (p == end)
    {
        return false;
    }

    if (end - p == 3)
    {
        if (REDUCT_CHAR_TO_LOWER(p[0]) == 'i' && REDUCT_CHAR_TO_LOWER(p[1]) == 'n' && REDUCT_CHAR_TO_LOWER(p[2]) == 'f')
        {
            *value = negative ? -REDUCT_INF : REDUCT_INF;
            return true;
        }

        if (p == start && REDUCT_CHAR_TO_LOWER(p[0]) == 'n' && REDUCT_CHAR_TO_LOWER(p[1]) == 'a' &&
            REDUCT_CHAR_TO_LOWER(p[2]) == 'n')
        {
            *value = REDUCT_NAN;
            return true;
        }
    }

    int base = 10;
    if (p + 1 < end && *p == '0')
    {
        char l = REDUCT_CHAR_TO_LOWER(p[1]);
        if (l == 'x')
        {
            base = 16;
            p += 2;
        }
        else if (l == 'o')
        {
            base = 8;
            p += 2;
        }
        else if (l == 'b')
        {
            base = 2;
            p += 2;
        }
    }

    if (base != 10)
    {
        uint64_t intValue = 0;
        bool hasDigits = false;
        bool sectionHasDigits = false;

        while (p < end)
        {
            if (*p == '_')
            {
                if (!sectionHasDigits)
                {
                    return false;
                }
                p++;
                continue;
            }

            int d = -1;
            unsigned char c = (unsigned char)*p;
            if (REDUCT_CHAR_IS_HEX_DIGIT(c))
            {
                d = reductCharTable[c].integer;
            }

            if (d < 0 || d >= base)
            {
                return false;
            }

            intValue = intValue * (uint64_t)base + (uint64_t)d;
            hasDigits = true;
            sectionHasDigits = true;
            p++;
        }

        if (!hasDigits || p != end || *(end - 1) == '_')
        {
            return false;
        }

        *value = negative ? -(double)intValue : (double)intValue;
        return true;
    }

    char text[REDUCT_NUMBER_MAX_LENGTH + 1];
    size_t written = 0;

    if (negative)
    {
        text[written++] = '-';
    }

    bool hasDigits = false;
    bool sectionHasDigits = false;
    bool inFraction = false;
    bool inExponent = false;
    int64_t exponentDigits = 0;

    if (*p == '.')
    {
        inFraction = true;
        text[written++] = '.';
        p++;
    }

    while (p < end)
    {
        unsigned char c = (unsigned char)*p;

        if (c == '_')
        {
            if (!sectionHasDigits)
            {
                return false;
            }
            p++;
            continue;
        }

        if (REDUCT_CHAR_IS_DIGIT(c))
        {
            hasDigits = true;
            sectionHasDigits = true;
            if (inExponent)
            {
                exponentDigits++;
            }
            text[written++] = (char)c;
        }
        else if (c == '.' && !inFraction && !inExponent)
        {
            if (*(p - 1) == '_')
            {
                return false;
            }
            inFraction = true;
            sectionHasDigits = false;
            text[written++] = '.';
        }
        else if (REDUCT_CHAR_TO_LOWER(c) == 'e' && !inExponent && hasDigits)
        {
            if (*(p - 1) == '_')
            {
                return false;
            }
            inExponent = true;
            sectionHasDigits = false;
            text[written++] = 'e';
            p++;
            if (p < end && (*p == '+' || *p == '-'))
            {
                text[written++] = (char)*p;
                p++;
            }
            continue;
        }
        else
        {
            return false;
        }

        p++;
    }

    if (!hasDigits || (inExponent && exponentDigits == 0) || p != end || *(end - 1) == '_')
    {
        return false;
    }

    text[written] = '\0';

    char* parsedEnd = NULL;
    double parsed = strtod(text, &parsedEnd);

    if (parsedEnd != text + written)
    {
        return false;
    }

    *value = parsed;
    return true;
}

REDUCT_API int reduct_number_format(char* buffer, size_t size, double value)
{
    assert(buffer != NULL || size == 0);

    char text[REDUCT_NUMBER_MAX_LENGTH + 1];
    int length;

    double integer = 0.0;
    if (value >= -9007199254740992.0 && value <= 9007199254740992.0 && modf(value, &integer) == 0.0)
    {
        length = snprintf(text, sizeof(text), "%.0f", value);
    }
    else
    {
        length = 0;

        for (int precision = 15; precision <= 17; precision++)
        {
            int candidate = snprintf(text, sizeof(text), "%.*g", precision, value);
            double parsed = 0.0;

            if (candidate > 0 && (size_t)candidate < sizeof(text) &&
                reduct_number_parse(text, (size_t)candidate, &parsed) && parsed == value)
            {
                length = candidate;
                break;
            }
        }

        if (length == 0)
        {
            length = snprintf(text, sizeof(text), "%.17g", value);
        }
    }

    if (length > 0 && size > 0)
    {
        size_t written = (size_t)length < size - 1 ? (size_t)length : size - 1;

        memcpy(buffer, text, written);
        buffer[written] = '\0';
    }

    return length;
}
