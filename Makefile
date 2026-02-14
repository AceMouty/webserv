CXX=c++
CXXFLAGS=-std=c++98 -Wall -Wextra -Werror -I./src

SRCS= \
	src/main.cpp \
  src/net/Socket.cpp \
  src/net/Epoll.cpp \
  src/net/Connection.cpp \
  src/net/ConnectionManager.cpp \
  src/http/Serialize.cpp \
  src/http/HttpParser.cpp \
  src/app/Router.cpp

OBJS=$(SRCS:.cpp=.o)

NAME=webserv_step2

all: $(NAME)

$(NAME): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $(NAME)

clean:
	rm -f $(OBJS)

fclean: clean
	rm -f $(NAME)

re: fclean all
