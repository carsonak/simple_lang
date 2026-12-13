#if __has_include(<readline/readline.h>) && __has_include(<readline/history.h>)
#define SLANG_HAS_READLINE 1
#include <readline/history.h>   // history
#include <readline/readline.h>  // readline
#else
#define SLANG_HAS_READLINE 0
#include <string.h>
#endif

#include "reader.h"
#include "xalloc.h"

static void _reader_update_stream(
	const char *const restrict prompt, FILE *const restrict stream
) _nonnull_pos(2);

/*!
 * @brief prompt the user for more input and update history.
 * @private @memberof reader
 *
 * @param prompt prompt to use.
 * @param stream pointer to the history file stream.
 */
static void _reader_update_stream(
	const char *const restrict prompt, FILE *const restrict stream
)
{
#if SLANG_HAS_READLINE
	const char *const restrict curr_line = readline(prompt);

	if (!curr_line)
		return;

	if (*curr_line == '\0')
	{
		fseek(stream, -1, SEEK_CUR);
		goto cleanup;
	}

	long int stream_offset = 0;
	int i = 1;
	HIST_ENTRY *const *restrict hist = history_list();

	for (; i <= 3 && history_length - i >= 0; i++)
	{
		HIST_ENTRY *restrict h = hist[history_length - i];

		if (!h)
			break;

		stream_offset += strlen(h->line) + 1;
		if (strcmp(h->line, curr_line) == 0)
		{
			// does this leave a hole in the array?
			free_history_entry(remove_history(history_length - i));
			break;
		}
	}

	add_history(curr_line);
	fseek(stream, -stream_offset, SEEK_CUR);
	if (history_length - i < 0)
		i--;

	hist = history_list();
	for (int h_i = history_length - i; h_i < history_length; h_i++)
	{
		HIST_ENTRY *restrict h = hist[h_i];

		if (h)
			fprintf(stream, "%s\n", h->line);
	}

	stream_offset = strlen(curr_line) + 1;
	fseek(stream, -stream_offset, SEEK_CUR);
cleanup:
	xfree((void *)curr_line);
#else
	char buffer[1024];

	if (prompt)
	{
		fputs(prompt, stdout);
		fflush(stdout);
	}

	if (!fgets(buffer, sizeof(buffer), stdin))
		return;

	const long pos = ftell(stream);
	fputs(buffer, stream);
	if (pos >= 0)
		fseek(stream, pos, SEEK_SET);
#endif
}

/*!
 * @brief read one character from the stream.
 * @public @memberof reader
 *
 * @param self pointer to a `reader` to use.
 * @return the character read, EOF on error.
 */
char reader_getc(reader *const restrict self)
{
	if (!self)
		return (EOF);

	char c = fgetc(self->stream);

	if (self->is_interactive && c == EOF)
	{
		_reader_update_stream(self->prompt, self->stream);
		c = fgetc(self->stream);
	}

	if (c == EOF)
		return (EOF);

	self->column++;
	if (c == '\n')
	{
		self->line++;
		self->column = 0;
	}

	return (c);
}

/*!
 * @brief get the next character in the stream without advancing the stream.
 * @public @memberof reader
 *
 * @param self pointer to a `reader` to use.
 * @return the next character in the stream, EOF on error.
 */
char reader_peekc(reader *const restrict self)
{
	if (!self)
		return (EOF);

	const len_ty line = self->line, column = self->column;
	const char c = reader_getc(self);

	self->line = line;
	self->column = column;
	if (c != EOF)
		ungetc(c, self->stream);

	return (c);
}

String *reader_getline(reader *const restrict self)
{
	if (!self)
		return (NULL);

	char buffer[512], c;
	StringView l = {0};
	String *restrict line = NULL;
	unsigned int buf_i = 0;

	do
	{
		c = reader_getc(self);
		if (c == EOF)
			break;

		if (buf_i >= sizeof(buffer) - 1)
		{
			buffer[buf_i] = 0;
			String *const old = line;

			line = string_cat(
				*stringview_from_string(&l, old),
				(StringView){.len = buf_i, .s = buffer}
			);
			string_delete(old);
			buf_i = 0;
			if (!line)
				goto error;
		}

		buffer[buf_i++] = c;
	} while (c != '\n');

	buffer[buf_i] = 0;
	String *const old = line;

	line = string_cat(
		*stringview_from_string(&l, old),
		(StringView){.len = buf_i, .s = buffer}
	);
	string_delete(old);
	buf_i = 0;
	if (!line)
	{
error:
		self->got_error = true;
	}

	return (line);
}
